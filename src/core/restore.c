#include "sb.h"
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdlib.h>

static int journal(sb_app *a, const char *job, const char *phase, json_object *req, const char *safety,
                   sb_error *e) {
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    int r = -1;
    if (sqlite3_prepare_v2(a->db, "INSERT OR REPLACE INTO restores(id,phase,request,safety) VALUES(?,?,?,?)",
                           -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, job, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, phase, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 3, json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 4, safety, -1, SQLITE_TRANSIENT);
        r = sqlite3_step(s) == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    return r ? sb_fail(e, "restore_journal", "Cannot durably record restore phase") : 0;
}
int sb_restore_recover(sb_app *a, sb_error *e) {
    sqlite3_stmt *s = NULL;
    int r = 0;
    if (sqlite3_prepare_v2(
            a->db,
            "SELECT id,phase,request,safety FROM restores WHERE phase NOT IN ('complete','rolled_back')", -1,
            &s, NULL) != SQLITE_OK)
        return -1;
    json_object *records = json_object_new_array();
    while (sqlite3_step(s) == SQLITE_ROW) {
        json_object *j = json_object_new_object();
        sb_setstr(j, "id", (const char *)sqlite3_column_text(s, 0));
        sb_setstr(j, "phase", (const char *)sqlite3_column_text(s, 1));
        sb_setstr(j, "request", (const char *)sqlite3_column_text(s, 2));
        sb_setstr(j, "safety", (const char *)sqlite3_column_text(s, 3));
        json_object_array_add(records, j);
    }
    sqlite3_finalize(s);
    for (size_t i = 0; i < json_object_array_length(records); i++) {
        json_object *v = json_object_array_get_idx(records, i);
        const char *raw = sb_str(v, "request", "");
        json_object *req = sb_parse(raw, strlen(raw), e);
        const char *id = sb_str(v, "id", "");
        if (!req || !a->fixture || !sb_id(id)) {
            if (req)
                json_object_put(req);
            r = -1;
            break;
        }
        const char *target = sb_str(req, "target", ""), *previous = sb_str(req, "previous", "");
        size_t rootlen = strlen(a->source);
        char parent[SB_PATH], expected[SB_PATH], leaf[128];
        snprintf(parent, sizeof(parent), "%s", target);
        char *slash = strrchr(parent, '/');
        if (!slash) {
            json_object_put(req);
            r = -1;
            break;
        }
        *slash = 0;
        snprintf(leaf, sizeof(leaf), ".sb-previous-%s", id);
        sb_path(expected, sizeof(expected), parent, leaf);
        if (strncmp(target, a->source, rootlen) || target[rootlen] != '/' ||
            !sb_relative(target + rootlen + 1) || strcmp(expected, previous)) {
            json_object_put(req);
            r = -1;
            break;
        }
        struct stat st;
        bool has_target = lstat(target, &st) == 0, has_previous = lstat(previous, &st) == 0;
        if (!has_target && has_previous) {
            if (rename(previous, target) || sb_sync_parent(target) ||
                journal(a, id, "rolled_back", req, sb_str(v, "safety", ""), e))
                r = -1;
        } else if (!has_previous && !strcmp(sb_str(v, "phase", ""), "prepared")) {
            if (journal(a, id, "rolled_back", req, sb_str(v, "safety", ""), e))
                r = -1;
        } else
            r = -1;
        json_object_put(req);
        if (r)
            break;
    }
    json_object_put(records);
    a->recovery_block = r != 0;
    return r ? sb_fail(e, "restore_recovery_required",
                       "Unfinished transaction preserved; conflicting operations blocked")
             : 0;
}
int sb_restore(sb_app *a, const char *job, json_object *req, sb_error *e) {
    if (a->recovery_block)
        return sb_fail(e, "restore_recovery_required",
                       "Resolve interrupted restore before further operations");
    if (!a->fixture)
        return sb_fail(e, "native_restore_unverified",
                       "PFS creation, protected metadata, registration and game exclusion have not passed "
                       "hardware acceptance");
    if (!sb_bool(req, "confirm", false) || !sb_id(sb_str(req, "target_user", "")))
        return sb_fail(e, "restore_confirmation", "Explicit confirmation and target user required");
    pthread_mutex_lock(&a->mutex);
    json_object *backups = sb_db_list(a, "backups"), *config = NULL;
    json_object_deep_copy(a->config, &config, NULL);
    pthread_mutex_unlock(&a->mutex);
    json_object *b = NULL, *p = NULL, *arr = sb_get(config, "storage");
    int r = -1;
    for (size_t i = 0; i < json_object_array_length(backups); i++) {
        json_object *v = json_object_array_get_idx(backups, i);
        if (!strcmp(sb_str(v, "id", ""), sb_str(req, "id", "")) &&
            !strcmp(sb_str(v, "provider", ""), sb_str(req, "provider", "")) &&
            !strcmp(sb_str(v, "representation", ""), sb_str(req, "representation", ""))) {
            b = v;
            break;
        }
    }
    if (!b) {
        sb_fail(e, "backup_missing", "Select an indexed archive");
        goto done;
    }
    for (size_t i = 0; i < json_object_array_length(arr); i++) {
        json_object *v = json_object_array_get_idx(arr, i);
        if (!strcmp(sb_str(v, "id", ""), sb_str(b, "provider", ""))) {
            p = v;
            break;
        }
    }
    if (!p) {
        sb_fail(e, "provider_missing", "Connection no longer configured");
        goto done;
    }
    sb_store store;
    if (sb_store_init(&store, p, e))
        goto done;
    char random[33], leaf[128], download[SB_PATH], plain[SB_PATH], hash[65];
    sb_random(random, 16);
    snprintf(leaf, sizeof(leaf), "staging/restore-%s.download", random);
    sb_path(download, sizeof(download), a->root, leaf);
    snprintf(leaf, sizeof(leaf), "staging/restore-%s.zip", random);
    sb_path(plain, sizeof(plain), a->root, leaf);
    if (sb_store_get(&store, sb_str(b, "key", ""), download, e) || sb_hash_file(download, hash, NULL, e) ||
        strcmp(hash, sb_str(b, "sha256", ""))) {
        sb_store_close(&store);
        unlink(download);
        sb_fail(e, "checksum_mismatch", "Restore download not verified");
        goto done;
    }
    sb_store_close(&store);
    const char *archive = download;
    size_t keylen = strlen(sb_str(b, "key", ""));
    if (keylen > 4 && !strcmp(sb_str(b, "key", "") + keylen - 4, ".sbe")) {
        if (sb_crypt_file(download, plain, sb_str(p, "archive_password", ""), true, e)) {
            unlink(download);
            goto done;
        }
        archive = plain;
    }
    json_object *m = NULL;
    if (sb_archive_verify(archive, &m, e)) {
        unlink(download);
        unlink(plain);
        goto done;
    }
    if (!sb_bool(m, "fixture", false) || strcmp(sb_str(m, "native_profile", ""), "synthetic-v1")) {
        json_object_put(m);
        unlink(download);
        unlink(plain);
        sb_fail(e, "native_profile", "Host restore accepts synthetic-v1 archives only");
        goto done;
    }
    const char *user = sb_str(req, "target_user", ""), *title = sb_str(m, "title_id", ""),
               *slot = sb_str(m, "save_id", "");
    if (strcmp(user, sb_str(m, "user_id", "")) && !sb_bool(req, "confirm_rebind", false)) {
        json_object_put(m);
        unlink(download);
        unlink(plain);
        sb_fail(e, "rebind_confirmation",
                "Different target profile requires explicit consent; fixture copy is not PS5 Resign");
        goto done;
    }
    sb_save current = {0};
    snprintf(current.user, sizeof(current.user), "%s", user);
    snprintf(current.title, sizeof(current.title), "%s", title);
    snprintf(current.slot, sizeof(current.slot), "%s", slot);
    char parentrel[256], parent[SB_PATH], target[SB_PATH], prepared[SB_PATH], old[SB_PATH], safety[SB_PATH];
    snprintf(parentrel, sizeof(parentrel), "%s/%s", user, title);
    if (sb_path(parent, sizeof(parent), a->source, parentrel) || sb_mkdirs(parent, 0700) ||
        sb_path(target, sizeof(target), parent, slot)) {
        json_object_put(m);
        goto restore_cleanup;
    }
    snprintf(leaf, sizeof(leaf), ".sb-prepared-%s", job);
    sb_path(prepared, sizeof(prepared), parent, leaf);
    snprintf(leaf, sizeof(leaf), ".sb-previous-%s", job);
    sb_path(old, sizeof(old), parent, leaf);
    snprintf(leaf, sizeof(leaf), "staging/safety-%s.zip", job);
    sb_path(safety, sizeof(safety), a->root, leaf);
    if (access(old, F_OK) == 0 || access(prepared, F_OK) == 0) {
        sb_fail(e, "restore_recovery_required", "Unfinished restore staging exists; reconcile before retry");
        json_object_put(m);
        goto restore_cleanup;
    }
    if (sb_platform_idle(a, &current, e) || sb_mkdirs(prepared, 0700) ||
        sb_archive_extract(archive, prepared, e)) {
        json_object_put(m);
        goto restore_cleanup;
    }
    struct stat st;
    bool existing = lstat(target, &st) == 0;
    if (existing) {
        if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) {
            sb_fail(e, "restore_target", "Unsafe restore target");
            json_object_put(m);
            goto restore_cleanup;
        }
        snprintf(current.root, sizeof(current.root), "%s", target);
        if (sb_save_collect(&current, e)) {
            free(current.files);
            json_object_put(m);
            goto restore_cleanup;
        }
        json_object *safe = sb_manifest(a, &current, job, "encrypted");
        int status = sb_archive_create(&current, safe, safety, e);
        json_object_put(safe);
        free(current.files);
        current.files = NULL;
        if (status) {
            json_object_put(m);
            goto restore_cleanup;
        }
    }
    sb_setstr(req, "target", target);
    sb_setstr(req, "prepared", prepared);
    sb_setstr(req, "previous", old);
    sb_setbool(req, "existed", existing);
    if (journal(a, job, "prepared", req, existing ? safety : "", e) || sb_platform_idle(a, &current, e)) {
        json_object_put(m);
        goto restore_cleanup;
    }
    if (existing && (rename(target, old) || sb_sync_parent(old))) {
        json_object_put(m);
        goto restore_cleanup;
    }
    if (journal(a, job, "old_moved", req, existing ? safety : "", e) || sb_platform_idle(a, &current, e) ||
        rename(prepared, target) || sb_sync_parent(target)) {
        if (existing && access(target, F_OK) != 0 && rename(old, target) == 0) {
            sb_sync_parent(target);
            journal(a, job, "rolled_back", req, safety, e);
        }
        json_object_put(m);
        sb_fail(e, "restore_failed", "Restore interrupted; original preserved in safety/previous directory");
        goto restore_cleanup;
    }
    if (journal(a, job, "installed", req, existing ? safety : "", e)) {
        json_object_put(m);
        goto restore_cleanup;
    }
    /* Structural verification is a host fixture result, never an in-game success claim. */
    snprintf(current.root, sizeof(current.root), "%s", target);
    if (sb_save_collect(&current, e) || strcmp(current.fingerprint, sb_str(m, "fingerprint", ""))) {
        char rejected[SB_PATH];
        snprintf(leaf, sizeof(leaf), ".sb-rejected-%s", job);
        sb_path(rejected, sizeof(rejected), parent, leaf);
        if (!rename(target, rejected) && (!existing || !rename(old, target))) {
            sb_sync_parent(target);
            journal(a, job, "rolled_back", req, existing ? safety : "", e);
        }
        sb_fail(e, "restore_verification", "Post-install fixture fingerprint mismatch");
        free(current.files);
        json_object_put(m);
        goto restore_cleanup;
    }
    free(current.files);
    json_object_put(m);
    r = journal(a, job, "complete", req, existing ? safety : "", e);
restore_cleanup:
    unlink(download);
    unlink(plain);
done:
    json_object_put(config);
    json_object_put(backups);
    return r;
}
