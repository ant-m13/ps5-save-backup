#include "sb.h"
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <time.h>

static json_object *connection(json_object *config, const char *id) {
    json_object *arr = sb_get(config, "storage");
    for (size_t i = 0; arr && i < json_object_array_length(arr); i++) {
        json_object *p = json_object_array_get_idx(arr, i);
        if (!strcmp(id, sb_str(p, "id", "")))
            return p;
    }
    return NULL;
}
static bool selected(json_object *request, const char *field, const char *value) {
    json_object *arr = sb_get(request, field);
    if (!arr || !json_object_array_length(arr))
        return true;
    for (size_t i = 0; i < json_object_array_length(arr); i++)
        if (!strcmp(value, json_object_get_string(json_object_array_get_idx(arr, i))))
            return true;
    return false;
}
static bool selected_pair(json_object *request, const sb_save *save) {
    json_object *pairs = sb_get(request, "selections");
    if (!pairs)
        return true;
    for (size_t i = 0; i < json_object_array_length(pairs); i++) {
        json_object *pair = json_object_array_get_idx(pairs, i);
        if (!strcmp(sb_str(pair, "user", ""), save->user) && !strcmp(sb_str(pair, "title", ""), save->title))
            return true;
    }
    return false;
}
static void destination_hash(json_object *p, char out[65]) {
    json_object *j = json_object_new_object();
    const char *keys[] = {"id",     "type",     "path",   "url",      "host",  "share",
                          "folder", "username", "domain", "password", "token", "archive_password",
                          "device"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++)
        sb_setstr(j, keys[i], sb_str(p, keys[i], ""));
    const char *text = json_object_to_json_string_ext(j, JSON_C_TO_STRING_PLAIN);
    sb_hash(text, strlen(text), out);
    json_object_put(j);
}
static bool delivered(sb_app *a, sb_save *save, json_object *p, const char *rep) {
    char identity[65];
    destination_hash(p, identity);
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    bool found = false;
    const char *sql =
        "SELECT b.key FROM backups b JOIN destinations d ON b.provider=d.id WHERE b.provider=? AND "
        "b.representation=? AND b.fingerprint=? AND d.identity=? AND json_extract(b.manifest,'$.user_id')=? "
        "AND json_extract(b.manifest,'$.title_id')=? AND json_extract(b.manifest,'$.save_id')=? AND "
        "json_extract(b.manifest,'$.device_id')=? LIMIT 1";
    if (sqlite3_prepare_v2(a->db, sql, -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, sb_str(p, "id", ""), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, rep, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 3, save->fingerprint, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 4, identity, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 5, save->user, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 6, save->title, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 7, save->slot, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 8, sb_str(a->config, "device_id", ""), -1, SQLITE_TRANSIENT);
        found = sqlite3_step(s) == SQLITE_ROW;
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    return found;
}
static int persist_plan(sb_app *a, const char *job, json_object *req, sb_error *e) {
    const char *text = json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN);
    if (strlen(text) > SB_MAX_JSON)
        return sb_fail(e, "plan_limit", "Split operation into fewer saves");
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    int r = -1;
    if (sqlite3_prepare_v2(a->db, "UPDATE jobs SET request=? WHERE id=?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, text, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, job, -1, SQLITE_TRANSIENT);
        r = sqlite3_step(s) == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    return r ? sb_fail(e, "database", "Cannot persist immutable delivery plan") : 0;
}
static uint64_t staged_bytes(sb_app *a) {
    char path[SB_PATH];
    sb_path(path, sizeof(path), a->root, "staging");
    DIR *d = opendir(path);
    if (!d)
        return UINT64_MAX;
    uint64_t total = 0;
    struct dirent *entry;
    while ((entry = readdir(d))) {
        struct stat st;
        if (!fstatat(dirfd(d), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode))
            total += (uint64_t)st.st_size;
    }
    closedir(d);
    return total;
}
static int make_plan(sb_app *a, const char *job, json_object *req, json_object *config, sb_error *e) {
    sb_inventory inv = {0};
    if (sb_scan(a, &inv, e))
        return -1;
    json_object *plan = json_object_new_array();
    json_object_object_add(req, "plan", plan);
    int r = -1;
    json_object *stores = sb_get(config, "storage");
    bool force = !strcmp(sb_str(req, "mode", "changed"), "all");
    for (size_t i = 0; i < inv.count; i++) {
        sb_save *s = &inv.items[i];
        if (!selected_pair(req, s) || !selected(req, "users", s->user) ||
            !selected(req, "titles", s->title) || !selected(req, "slots", s->slot))
            continue;
        bool excluded = false;
        json_object *ex = sb_get(config, "excluded");
        for (size_t n = 0; ex && n < json_object_array_length(ex); n++)
            if (!strcmp(s->title, json_object_get_string(json_object_array_get_idx(ex, n))) ||
                !strcmp(s->user, json_object_get_string(json_object_array_get_idx(ex, n))))
                excluded = true;
        if (excluded)
            continue;
        if (sb_cancelled(a, job)) {
            sb_fail(e, "cancelled", "Operation cancelled");
            goto done;
        }
        if (sb_platform_idle(a, s, e) || sb_save_collect(s, e))
            goto done;
        char id[33];
        if (sb_random(id, 16))
            goto done;
        int64_t snapshot_time = time(NULL);
        for (unsigned repindex = 0; repindex < 2; repindex++) {
            const char *rep = repindex ? "decrypted" : "encrypted";
            bool needed = false;
            for (size_t n = 0; n < json_object_array_length(stores); n++) {
                json_object *p = json_object_array_get_idx(stores, n);
                if (!sb_bool(p, "enabled", true) || !selected(req, "providers", sb_str(p, "id", "")))
                    continue;
                const char *choice = sb_str(req, "representation", sb_str(p, "representation", "inherit"));
                if (!strcmp(choice, "inherit"))
                    choice = sb_str(config, "representation", "both");
                if ((!strcmp(choice, "both") || !strcmp(choice, rep)) && (force || !delivered(a, s, p, rep)))
                    needed = true;
            }
            if (!needed)
                continue;
            uint64_t limit = (uint64_t)sb_num(config, "staging_limit_mb", 4096) * 1024 * 1024,
                     used = staged_bytes(a);
            struct statvfs fs;
            if (used > limit || s->bytes + SB_MAX_JSON > limit - used || statvfs(a->root, &fs) ||
                (uint64_t)fs.f_bavail * fs.f_frsize < s->bytes + SB_MAX_JSON) {
                sb_fail(e, "staging_full", "Staging quota or available space insufficient");
                goto done;
            }
            json_object *m = sb_manifest(a, s, id, rep);
            sb_setnum(m, "created", snapshot_time);
            char leaf[128], archive[SB_PATH];
            snprintf(leaf, sizeof(leaf), "staging/%s.%s.zip", id, rep);
            sb_path(archive, sizeof(archive), a->root, leaf);
            if (sb_archive_create(s, m, archive, e) || sb_platform_idle(a, s, e)) {
                json_object_put(m);
                goto done;
            }
            /* Re-hash all source bytes to detect changes between the two representations. */
            char fingerprint[65];
            snprintf(fingerprint, sizeof(fingerprint), "%s", s->fingerprint);
            if (sb_save_collect(s, e) || strcmp(fingerprint, s->fingerprint)) {
                json_object_put(m);
                sb_fail(e, "source_changed", "Snapshot changed; incomplete version retained in staging");
                goto done;
            }
            for (size_t n = 0; n < json_object_array_length(stores); n++) {
                json_object *p = json_object_array_get_idx(stores, n);
                if (!sb_bool(p, "enabled", true) || !selected(req, "providers", sb_str(p, "id", "")))
                    continue;
                const char *choice = sb_str(req, "representation", sb_str(p, "representation", "inherit"));
                if (!strcmp(choice, "inherit"))
                    choice = sb_str(config, "representation", "both");
                if (strcmp(choice, "both") && strcmp(choice, rep))
                    continue;
                if (!force && delivered(a, s, p, rep))
                    continue;
                char payload[SB_PATH];
                snprintf(payload, sizeof(payload), "%s", archive);
                bool encrypted = *sb_str(p, "archive_password", "") != 0;
                if (encrypted) {
                    char suffix[256];
                    snprintf(suffix, sizeof(suffix), "staging/%s.%s.%s.sbe", id, rep, sb_str(p, "id", ""));
                    sb_path(payload, sizeof(payload), a->root, suffix);
                    if (sb_crypt_file(archive, payload, sb_str(p, "archive_password", ""), false, e)) {
                        json_object_put(m);
                        goto done;
                    }
                }
                char hash[65], identity[65], key[1024];
                if (sb_hash_file(payload, hash, NULL, e)) {
                    json_object_put(m);
                    goto done;
                }
                destination_hash(p, identity);
                int len = snprintf(key, sizeof(key), "PS5SaveBackup/v1/devices/%s/%s/%s/%s/%s.%s.%s",
                                   sb_str(config, "device_id", ""), s->user, s->title, s->slot, id, rep,
                                   encrypted ? "sbe" : "zip");
                if (len < 0 || len >= (int)sizeof(key)) {
                    json_object_put(m);
                    goto done;
                }
                json_object *v = json_object_new_object();
                sb_setstr(v, "provider", sb_str(p, "id", ""));
                sb_setstr(v, "identity", identity);
                sb_setstr(v, "staging", payload);
                sb_setstr(v, "key", key);
                sb_setstr(v, "sha256", hash);
                sb_setbool(v, "encrypted", encrypted);
                sb_setstr(v, "state", "pending");
                json_object_object_add(v, "manifest", json_object_get(m));
                json_object_array_add(plan, v);
            }
            json_object_put(m);
        }
        /* Keep only one slot's bounded file inventory in RAM. Plans own JSON
         * copies of metadata and immutable staging paths, never this table. */
        free(s->files);
        s->files = NULL;
    }
    r = persist_plan(a, job, req, e);
done:
    sb_inventory_free(&inv);
    return r;
}
static int readback(sb_app *a, sb_store *store, const char *key, const char *expected, sb_error *e) {
    char random[33], leaf[96], path[SB_PATH], hash[65];
    if (sb_random(random, 16))
        return -1;
    snprintf(leaf, sizeof(leaf), "staging/readback-%s", random);
    sb_path(path, sizeof(path), a->root, leaf);
    int r = sb_store_get(store, key, path, e);
    if (!r)
        r = sb_hash_file(path, hash, NULL, e);
    unlink(path);
    if (!r && strcmp(hash, expected))
        r = sb_fail(e, "checksum_mismatch", "Destination read-back SHA-256 mismatch");
    return r;
}
static int index_delivery(sb_app *a, json_object *v, json_object *provider, sb_error *e) {
    json_object *m = sb_get(v, "manifest");
    const char *id = sb_str(m, "backup_id", "");
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    int r = -1;
    if (sqlite3_prepare_v2(a->db,
                           "INSERT OR REPLACE INTO "
                           "backups(id,provider,representation,key,sha256,fingerprint,manifest,created,"
                           "verified) VALUES(?,?,?,?,?,?,?,?,?)",
                           -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, sb_str(v, "provider", ""), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 3, sb_str(m, "representation", ""), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 4, sb_str(v, "key", ""), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 5, sb_str(v, "sha256", ""), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 6, sb_str(m, "fingerprint", ""), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 7, json_object_to_json_string_ext(m, JSON_C_TO_STRING_PLAIN), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_int64(s, 8, sb_num(m, "created", 0));
        sqlite3_bind_int64(s, 9, time(NULL));
        r = sqlite3_step(s) == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(s);
    s = NULL;
    if (!r)
        r = sb_db_exec(a,
                       "UPDATE backups SET pinned=coalesce((SELECT pinned FROM pins WHERE pins.id=backups.id "
                       "AND pins.provider=backups.provider),pinned)",
                       e);
    if (!r && sqlite3_prepare_v2(a->db, "INSERT OR REPLACE INTO destinations(id,identity) VALUES(?,?)", -1,
                                 &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, sb_str(provider, "id", ""), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, sb_str(v, "identity", ""), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) != SQLITE_DONE)
            r = -1;
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    return r ? sb_fail(e, "database", "Cannot index confirmed delivery") : 0;
}
static int deliver(sb_app *a, json_object *v, json_object *provider, sb_error *e) {
    char identity[65];
    destination_hash(provider, identity);
    if (strcmp(identity, sb_str(v, "identity", "")))
        return sb_fail(e, "destination_changed",
                       "Connection changed since the immutable snapshot; review queued job");
    sb_store store;
    if (sb_store_init(&store, provider, e))
        return -1;
    const char *key = sb_str(v, "key", ""), *hash = sb_str(v, "sha256", "");
    char parent[1024], tmp[1152], random[33];
    int r = -1;
    snprintf(parent, sizeof(parent), "%s", key);
    char *slash = strrchr(parent, '/');
    if (!slash)
        goto done;
    *slash = 0;
    if (sb_store_mkdir(&store, parent, e) || sb_random(random, 16))
        goto done;
    uint64_t size = 0;
    sb_error stat_error = {0};
    bool exists = !sb_store_stat(&store, key, &size, &stat_error);
    if (!exists && strcmp(stat_error.code, "not_found")) {
        *e = stat_error;
        goto done;
    }
    if (!exists) {
        snprintf(tmp, sizeof(tmp), "%s.pending-%s", key, random);
        if (sb_store_put(&store, tmp, sb_str(v, "staging", ""), e) || readback(a, &store, tmp, hash, e) ||
            sb_store_publish(&store, tmp, key, e))
            goto done;
    }
    if (readback(a, &store, key, hash, e))
        goto done;
    json_object *marker = json_object_new_object();
    sb_setnum(marker, "schema", 1);
    sb_setbool(marker, "complete", true);
    sb_setstr(marker, "archive", key);
    sb_setstr(marker, "sha256", hash);
    sb_setbool(marker, "encrypted", sb_bool(v, "encrypted", false));
    sb_setbool(marker, "pinned", false);
    /* An encrypted archive exposes only identifiers required for discovery, not its full file table. */
    if (!sb_bool(v, "encrypted", false))
        json_object_object_add(marker, "manifest", json_object_get(sb_get(v, "manifest")));
    char local[SB_PATH], leaf[128], markerkey[1100], markertmp[1200], markerhash[65];
    snprintf(leaf, sizeof(leaf), "staging/marker-%s.json", random);
    sb_path(local, sizeof(local), a->root, leaf);
    snprintf(markerkey, sizeof(markerkey), "%s.commit.json", key);
    snprintf(markertmp, sizeof(markertmp), "%s.pending-%s", markerkey, random);
    if (sb_atomic_json(local, marker, e) || sb_hash_file(local, markerhash, NULL, e)) {
        json_object_put(marker);
        goto done;
    }
    json_object_put(marker);
    sb_error existing = {0};
    if (sb_store_stat(&store, markerkey, &size, &existing)) {
        if (strcmp(existing.code, "not_found")) {
            *e = existing;
            unlink(local);
            goto done;
        }
        if (sb_store_put(&store, markertmp, local, e) || readback(a, &store, markertmp, markerhash, e) ||
            sb_store_publish(&store, markertmp, markerkey, e)) {
            unlink(local);
            goto done;
        }
    }
    if (readback(a, &store, markerkey, markerhash, e)) {
        unlink(local);
        goto done;
    }
    unlink(local);
    r = index_delivery(a, v, provider, e);
done:
    sb_store_close(&store);
    return r;
}
int sb_backup(sb_app *a, const char *job, json_object *req, sb_error *e) {
    if (a->recovery_block)
        return sb_fail(e, "restore_recovery_required", "Resolve interrupted restore before backups");
    pthread_mutex_lock(&a->mutex);
    json_object *config = NULL;
    json_object_deep_copy(a->config, &config, NULL);
    pthread_mutex_unlock(&a->mutex);
    if (!config)
        return -1;
    int r = -1;
    if (!sb_bool(config, "setup_complete", false)) {
        sb_fail(e, "setup_required", "Complete setup before backup");
        goto done;
    }
    if (!sb_get(req, "plan") && make_plan(a, job, req, config, e))
        goto done;
    json_object *plan = sb_get(req, "plan");
    unsigned total = (unsigned)json_object_array_length(plan), complete = 0, failed = 0;
    for (size_t i = 0; i < json_object_array_length(plan); i++) {
        json_object *v = json_object_array_get_idx(plan, i);
        if (!strcmp(sb_str(v, "state", ""), "complete")) {
            complete++;
            continue;
        }
        if (sb_cancelled(a, job)) {
            sb_fail(e, "cancelled", "Cancelled; staging retained");
            goto done;
        }
        sb_job_state(a, job, "running", "", complete, total);
        json_object *p = connection(config, sb_str(v, "provider", ""));
        sb_error error = {0};
        if (!p || !sb_bool(p, "enabled", true) || deliver(a, v, p, &error)) {
            failed++;
            sb_setstr(v, "state", "failed");
            sb_setstr(v, "code", *error.code ? error.code : "provider_disabled");
            *e = error;
        } else {
            complete++;
            sb_setstr(v, "state", "complete");
            sb_setstr(v, "code", "");
        }
        if (persist_plan(a, job, req, e))
            goto done;
    }
    sb_job_state(a, job, failed ? (complete ? "partial" : "failed") : "complete", failed ? e->code : "",
                 complete, total);
    if (!failed) {
        for (size_t i = 0; i < json_object_array_length(plan); i++) {
            json_object *v = json_object_array_get_idx(plan, i);
            unlink(sb_str(v, "staging", ""));
            json_object *m = sb_get(v, "manifest");
            char leaf[160], original[SB_PATH];
            snprintf(leaf, sizeof(leaf), "staging/%s.%s.zip", sb_str(m, "backup_id", ""),
                     sb_str(m, "representation", ""));
            sb_path(original, sizeof(original), a->root, leaf);
            unlink(original);
        }
        if (total)
            sb_rotate(a, config);
        r = 0;
    } else
        r = complete ? 1 : -1;
done:
    json_object_put(config);
    return r;
}

int sb_verify_job(sb_app *a, const char *job, json_object *req, sb_error *e) {
    const char *id = sb_str(req, "id", ""), *provider_id = sb_str(req, "provider", "");
    pthread_mutex_lock(&a->mutex);
    json_object *config = NULL;
    json_object_deep_copy(a->config, &config, NULL);
    json_object *backups = sb_db_list(a, "backups");
    pthread_mutex_unlock(&a->mutex);
    int r = 0;
    unsigned done = 0, failed = 0;
    for (size_t i = 0; i < json_object_array_length(backups); i++) {
        json_object *v = json_object_array_get_idx(backups, i);
        if ((*id && strcmp(id, sb_str(v, "id", ""))) ||
            (*provider_id && strcmp(provider_id, sb_str(v, "provider", ""))))
            continue;
        if (sb_cancelled(a, job)) {
            r = sb_fail(e, "cancelled", "Verification cancelled");
            break;
        }
        json_object *p = connection(config, sb_str(v, "provider", ""));
        sb_store s;
        if (!p || sb_store_init(&s, p, e)) {
            failed++;
            continue;
        }
        char random[33], leaf[128], downloaded[SB_PATH], plain[SB_PATH], hash[65];
        sb_random(random, 16);
        snprintf(leaf, sizeof(leaf), "staging/verify-%s.download", random);
        sb_path(downloaded, sizeof(downloaded), a->root, leaf);
        snprintf(leaf, sizeof(leaf), "staging/verify-%s.zip", random);
        sb_path(plain, sizeof(plain), a->root, leaf);
        sb_error current = {0};
        int status = sb_store_get(&s, sb_str(v, "key", ""), downloaded, &current);
        if (!status)
            status = sb_hash_file(downloaded, hash, NULL, &current);
        if (!status && strcmp(hash, sb_str(v, "sha256", "")))
            status = sb_fail(&current, "checksum_mismatch", "Archive hash mismatch");
        const char *key = sb_str(v, "key", "");
        size_t keylen = strlen(key);
        bool encrypted = keylen > 4 && !strcmp(key + keylen - 4, ".sbe");
        if (!status && encrypted)
            status = sb_crypt_file(downloaded, plain, sb_str(p, "archive_password", ""), true, &current);
        if (!status)
            status = sb_archive_verify(encrypted ? plain : downloaded, NULL, &current);
        unlink(downloaded);
        unlink(plain);
        sb_store_close(&s);
        pthread_mutex_lock(&a->mutex);
        sqlite3_stmt *statement = NULL;
        if (sqlite3_prepare_v2(a->db,
                               "UPDATE backups SET verified=? WHERE id=? AND provider=? AND representation=?",
                               -1, &statement, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(statement, 1, status ? 0 : time(NULL));
            sqlite3_bind_text(statement, 2, sb_str(v, "id", ""), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(statement, 3, sb_str(v, "provider", ""), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(statement, 4, sb_str(v, "representation", ""), -1, SQLITE_TRANSIENT);
            sqlite3_step(statement);
        }
        sqlite3_finalize(statement);
        pthread_mutex_unlock(&a->mutex);
        if (status) {
            failed++;
            *e = current;
        } else
            done++;
        sb_job_state(a, job, "running", "", done, (unsigned)json_object_array_length(backups));
    }
    if (failed) {
        r = done ? 1 : -1;
        if (done)
            sb_job_state(a, job, "partial", e->code, done, done + failed);
    }
    json_object_put(config);
    json_object_put(backups);
    return r;
}

static int catalog_walk(sb_app *a, sb_store *store, const char *prefix, unsigned depth, unsigned *seen,
                        sb_error *e) {
    if (depth > 8 || *seen > 10000)
        return sb_fail(e, "catalog_limit", "Catalog exceeds traversal budget");
    for (unsigned offset = 0;; offset += 128) {
        json_object *arr = sb_store_list(store, prefix, offset, e);
        if (!arr)
            return -1;
        size_t n = json_object_array_length(arr);
        int r = 0;
        for (size_t i = 0; i < n; i++) {
            json_object *entry = json_object_array_get_idx(arr, i);
            const char *name = sb_str(entry, "name", "");
            char key[SB_PATH];
            if (sb_path(key, sizeof(key), prefix, name) || !sb_relative(key)) {
                r = -1;
                break;
            }
            (*seen)++;
            if (sb_bool(entry, "directory", false)) {
                if (catalog_walk(a, store, key, depth + 1, seen, e)) {
                    r = -1;
                    break;
                }
                continue;
            }
            size_t len = strlen(name);
            if (strstr(name, ".pin.") && len > 5 && !strcmp(name + len - 5, ".json")) {
                char random[33], leaf[96], local[SB_PATH];
                sb_random(random, 16);
                snprintf(leaf, sizeof(leaf), "staging/pin-index-%s", random);
                sb_path(local, sizeof(local), a->root, leaf);
                if (sb_store_get_limit(store, key, local, 32768, e)) {
                    r = -1;
                    break;
                }
                json_object *record = sb_read_json(local, e);
                unlink(local);
                if (!record) {
                    r = -1;
                    break;
                }
                r = sb_pin_record(a, sb_str(store->config, "id", ""), record, e);
                json_object_put(record);
                if (r)
                    break;
                continue;
            }
            if (len < 12 || strcmp(name + len - 12, ".commit.json"))
                continue;
            char random[33], leaf[100], local[SB_PATH];
            sb_random(random, 16);
            snprintf(leaf, sizeof(leaf), "staging/catalog-%s", random);
            sb_path(local, sizeof(local), a->root, leaf);
            uint64_t bytes = 0;
            sb_error stat_error = {0};
            if (!sb_store_stat(store, key, &bytes, &stat_error) && bytes != UINT64_MAX && bytes > SB_MAX_JSON)
                continue;
            if (sb_store_get_limit(store, key, local, SB_MAX_JSON, e)) {
                r = -1;
                break;
            }
            json_object *marker = sb_read_json(local, e);
            unlink(local);
            if (!marker) {
                r = -1;
                break;
            }
            json_object *m = sb_get(marker, "manifest");
            const char *archive = sb_str(marker, "archive", "");
            char expected[SB_PATH];
            snprintf(expected, sizeof(expected), "%.*s", (int)(strlen(key) - 12), key);
            if (sb_num(marker, "schema", 0) != 1 || !sb_bool(marker, "complete", false) ||
                strcmp(archive, expected) || !sb_relative(archive) ||
                strlen(sb_str(marker, "sha256", "")) != 64) {
                json_object_put(marker);
                r = sb_fail(e, "catalog_invalid", "Invalid commit marker");
                break;
            }
            /* A remote marker is not trusted as a manifest or verification claim. */
            if (!sb_bool(marker, "encrypted", false) || *sb_str(store->config, "archive_password", "")) {
                char crypt[SB_PATH], plain[SB_PATH];
                snprintf(leaf, sizeof(leaf), "staging/catalog-%s.sbe", random);
                sb_path(crypt, sizeof(crypt), a->root, leaf);
                snprintf(leaf, sizeof(leaf), "staging/catalog-%s.zip", random);
                sb_path(plain, sizeof(plain), a->root, leaf);
                char actual[65];
                bool encrypted = sb_bool(marker, "encrypted", false);
                json_object *actual_manifest = NULL;
                if (sb_store_get(store, archive, crypt, e) || sb_hash_file(crypt, actual, NULL, e) ||
                    strcmp(actual, sb_str(marker, "sha256", "")) ||
                    (encrypted &&
                     sb_crypt_file(crypt, plain, sb_str(store->config, "archive_password", ""), true, e)) ||
                    sb_archive_verify(encrypted ? plain : crypt, &actual_manifest, e)) {
                    unlink(crypt);
                    unlink(plain);
                    json_object_put(marker);
                    r = sb_fail(e, "catalog_verification", "Catalog archive cannot be fully verified");
                    break;
                }
                unlink(crypt);
                unlink(plain);
                json_object_object_add(marker, "manifest", actual_manifest);
                m = actual_manifest;
            }
            if (m) {
                json_object *v = json_object_new_object();
                sb_setstr(v, "provider", sb_str(store->config, "id", ""));
                sb_setstr(v, "key", archive);
                sb_setstr(v, "sha256", sb_str(marker, "sha256", ""));
                char identity[65];
                destination_hash(store->config, identity);
                sb_setstr(v, "identity", identity);
                json_object_object_add(v, "manifest", json_object_get(m));
                r = index_delivery(a, v, store->config, e);
                json_object_put(v);
            }
            json_object_put(marker);
            if (r)
                break;
        }
        json_object_put(arr);
        if (r)
            return r;
        if (n < 128)
            break;
    }
    return 0;
}
int sb_reindex(sb_app *a, const char *job, json_object *req, sb_error *e) {
    (void)job;
    pthread_mutex_lock(&a->mutex);
    json_object *cfg = NULL;
    json_object_deep_copy(a->config, &cfg, NULL);
    pthread_mutex_unlock(&a->mutex);
    json_object *arr = sb_get(cfg, "storage");
    int r = 0;
    for (size_t i = 0; i < json_object_array_length(arr); i++) {
        json_object *p = json_object_array_get_idx(arr, i);
        if (!selected(req, "providers", sb_str(p, "id", "")))
            continue;
        sb_store s;
        unsigned seen = 0;
        if (sb_store_init(&s, p, e)) {
            r = -1;
            break;
        }
        r = catalog_walk(a, &s, "PS5SaveBackup/v1/devices", 0, &seen, e);
        sb_store_close(&s);
        if (r)
            break;
    }
    json_object_put(cfg);
    return r;
}
