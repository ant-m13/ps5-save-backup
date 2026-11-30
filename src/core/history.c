#include "sb.h"
#include <string.h>
#include <unistd.h>
#include <time.h>

int sb_pin_record(sb_app *a, const char *provider, json_object *record, sb_error *e) {
    const char *id = sb_str(record, "backup_id", "");
    int64_t revision = sb_num(record, "revision", -1);
    if (sb_num(record, "schema", 0) != 1 || !sb_id(id) || revision < 1 || revision > 1000000000)
        return sb_fail(e, "pin_record", "Invalid pin record");
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    int r = -1;
    const char *sql =
        "INSERT INTO pins(id,provider,revision,pinned) VALUES(?,?,?,?) ON CONFLICT(id,provider) DO UPDATE "
        "SET pinned=CASE WHEN excluded.revision=pins.revision THEN max(pins.pinned,excluded.pinned) ELSE "
        "excluded.pinned END,revision=excluded.revision WHERE excluded.revision>=pins.revision";
    if (sqlite3_prepare_v2(a->db, sql, -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, provider, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(s, 3, revision);
        sqlite3_bind_int(s, 4, sb_bool(record, "pinned", true));
        r = sqlite3_step(s) == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(s);
    s = NULL;
    if (!r &&
        sqlite3_prepare_v2(a->db,
                           "UPDATE backups SET pinned=(SELECT pinned FROM pins WHERE pins.id=backups.id AND "
                           "pins.provider=backups.provider) WHERE id=? AND provider=?",
                           -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, provider, -1, SQLITE_TRANSIENT);
        r = sqlite3_step(s) == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    return r ? sb_fail(e, "database", "Cannot index pin record") : 0;
}
int sb_pin(sb_app *a, const char *job, json_object *req, sb_error *e) {
    (void)job;
    const char *id = sb_str(req, "id", ""), *provider = sb_str(req, "provider", "");
    pthread_mutex_lock(&a->mutex);
    json_object *backups = sb_db_list(a, "backups"), *cfg = NULL;
    json_object_deep_copy(a->config, &cfg, NULL);
    pthread_mutex_unlock(&a->mutex);
    int r = -1;
    json_object *p = NULL, *b = NULL, *stores = sb_get(cfg, "storage");
    for (size_t i = 0; i < json_object_array_length(stores); i++) {
        json_object *v = json_object_array_get_idx(stores, i);
        if (!strcmp(sb_str(v, "id", ""), provider)) {
            p = v;
            break;
        }
    }
    for (size_t i = 0; i < json_object_array_length(backups); i++) {
        json_object *v = json_object_array_get_idx(backups, i);
        if (!strcmp(sb_str(v, "id", ""), id) && !strcmp(sb_str(v, "provider", ""), provider)) {
            b = v;
            break;
        }
    }
    if (!p || !b) {
        sb_fail(e, "backup_missing", "Version or connection missing");
        goto done;
    }
    sb_store s;
    if (sb_store_init(&s, p, e))
        goto done;
    char parent[1024];
    snprintf(parent, sizeof(parent), "%s", sb_str(b, "key", ""));
    char *slash = strrchr(parent, '/');
    if (!slash) {
        sb_store_close(&s);
        goto done;
    }
    *slash = 0;
    int64_t revision = 0;
    for (unsigned offset = 0;; offset += 128) {
        json_object *list = sb_store_list(&s, parent, offset, e);
        if (!list) {
            sb_store_close(&s);
            goto done;
        }
        size_t n = json_object_array_length(list);
        for (size_t i = 0; i < n; i++) {
            const char *name = sb_str(json_object_array_get_idx(list, i), "name", "");
            size_t prefix = strlen(id);
            if (strncmp(name, id, prefix) || strncmp(name + prefix, ".pin.", 5))
                continue;
            char key[SB_PATH], leaf[128], local[SB_PATH], random[33];
            sb_random(random, 16);
            sb_path(key, sizeof(key), parent, name);
            snprintf(leaf, sizeof(leaf), "staging/pin-read-%s", random);
            sb_path(local, sizeof(local), a->root, leaf);
            if (sb_store_get_limit(&s, key, local, 32768, e)) {
                json_object_put(list);
                sb_store_close(&s);
                goto done;
            }
            json_object *rec = sb_read_json(local, e);
            unlink(local);
            if (!rec || strcmp(sb_str(rec, "backup_id", ""), id) || sb_num(rec, "schema", 0) != 1) {
                if (rec)
                    json_object_put(rec);
                json_object_put(list);
                sb_store_close(&s);
                goto done;
            }
            int64_t v = sb_num(rec, "revision", 0);
            if (v > revision)
                revision = v;
            json_object_put(rec);
        }
        json_object_put(list);
        if (n < 128)
            break;
        if (offset > 100000) {
            sb_store_close(&s);
            sb_fail(e, "catalog_limit", "Pin history exceeds scan budget");
            goto done;
        }
    }
    json_object *rec = json_object_new_object();
    sb_setnum(rec, "schema", 1);
    sb_setstr(rec, "backup_id", id);
    sb_setnum(rec, "revision", revision + 1);
    sb_setbool(rec, "pinned", sb_bool(req, "pinned", true));
    sb_setnum(rec, "created", time(NULL));
    char random[33], name[256], key[SB_PATH], pending[SB_PATH], leaf[128], local[SB_PATH], read[SB_PATH],
        h1[65], h2[65];
    sb_random(random, 16);
    snprintf(name, sizeof(name), "%s.pin.%010lld.%s.json", id, (long long)revision + 1, random);
    sb_path(key, sizeof(key), parent, name);
    snprintf(name, sizeof(name), "%s.pending-%s", id, random);
    sb_path(pending, sizeof(pending), parent, name);
    snprintf(leaf, sizeof(leaf), "staging/pin-%s.json", random);
    sb_path(local, sizeof(local), a->root, leaf);
    snprintf(leaf, sizeof(leaf), "staging/pin-check-%s.json", random);
    sb_path(read, sizeof(read), a->root, leaf);
    if (!sb_atomic_json(local, rec, e) && !sb_store_put(&s, pending, local, e) &&
        !sb_store_publish(&s, pending, key, e) && !sb_store_get_limit(&s, key, read, 32768, e) &&
        !sb_hash_file(local, h1, NULL, e) && !sb_hash_file(read, h2, NULL, e) && !strcmp(h1, h2))
        r = sb_pin_record(a, provider, rec, e);
    unlink(local);
    unlink(read);
    json_object_put(rec);
    sb_store_close(&s);
done:
    json_object_put(backups);
    json_object_put(cfg);
    if (r && !*e->code)
        sb_fail(e, "pin_failed", "Pin event was not durably confirmed");
    return r;
}
static bool pinned_on_disk(sb_app *a, sb_store *s, const char *parent, const char *id) {
    int64_t revision = 0;
    bool pinned = false;
    sb_error e = {0};
    for (unsigned offset = 0; offset < 10000; offset += 128) {
        json_object *arr = sb_store_list(s, parent, offset, &e);
        if (!arr)
            return true;
        size_t n = json_object_array_length(arr);
        for (size_t i = 0; i < n; i++) {
            const char *name = sb_str(json_object_array_get_idx(arr, i), "name", "");
            if (strncmp(name, id, strlen(id)) || strncmp(name + strlen(id), ".pin.", 5))
                continue;
            char key[SB_PATH], file[SB_PATH], random[33], leaf[128];
            sb_random(random, 16);
            sb_path(key, sizeof(key), parent, name);
            snprintf(leaf, sizeof(leaf), "staging/rotation-pin-%s", random);
            sb_path(file, sizeof(file), a->root, leaf);
            if (sb_store_get_limit(s, key, file, 32768, &e)) {
                json_object_put(arr);
                return true;
            }
            json_object *rec = sb_read_json(file, &e);
            unlink(file);
            if (!rec || sb_num(rec, "schema", 0) != 1 || strcmp(sb_str(rec, "backup_id", ""), id) ||
                sb_num(rec, "revision", 0) < 1) {
                if (rec)
                    json_object_put(rec);
                json_object_put(arr);
                return true;
            }
            int64_t v = sb_num(rec, "revision", 0);
            if (v > revision) {
                revision = v;
                pinned = sb_bool(rec, "pinned", true);
            } else if (v == revision)
                pinned = pinned || sb_bool(rec, "pinned", true);
            json_object_put(rec);
        }
        json_object_put(arr);
        if (n < 128)
            return pinned;
    }
    return true;
}
static bool same_save(json_object *a, json_object *b) {
    const char *keys[] = {"device_id", "user_id", "title_id", "save_id"};
    for (unsigned i = 0; i < 4; i++)
        if (strcmp(sb_str(a, keys[i], ""), sb_str(b, keys[i], "")))
            return false;
    return true;
}
static bool owned_archive(sb_app *a, sb_store *s, json_object *b) {
    const char *key = sb_str(b, "key", "");
    char markerkey[SB_PATH], path[SB_PATH], plain[SB_PATH], leaf[128], random[33], hash[65];
    sb_error e = {0};
    sb_random(random, 16);
    snprintf(markerkey, sizeof(markerkey), "%s.commit.json", key);
    snprintf(leaf, sizeof(leaf), "staging/rotation-%s", random);
    sb_path(path, sizeof(path), a->root, leaf);
    snprintf(leaf, sizeof(leaf), "staging/rotation-%s.zip", random);
    sb_path(plain, sizeof(plain), a->root, leaf);
    if (sb_store_get_limit(s, markerkey, path, SB_MAX_JSON, &e))
        return false;
    json_object *marker = sb_read_json(path, &e);
    unlink(path);
    bool ok = marker && sb_num(marker, "schema", 0) == 1 && sb_bool(marker, "complete", false) &&
              !strcmp(sb_str(marker, "archive", ""), key) &&
              !strcmp(sb_str(marker, "sha256", ""), sb_str(b, "sha256", ""));
    json_object *manifest = NULL;
    if (ok) {
        ok = !sb_store_get(s, key, path, &e) && !sb_hash_file(path, hash, NULL, &e) &&
             !strcmp(hash, sb_str(b, "sha256", ""));
        bool crypt = sb_bool(marker, "encrypted", false);
        if (ok && crypt)
            ok = !sb_crypt_file(path, plain, sb_str(s->config, "archive_password", ""), true, &e);
        if (ok)
            ok = !sb_archive_verify(crypt ? plain : path, &manifest, &e);
    }
    if (ok)
        ok = !strcmp(sb_str(manifest, "device_id", ""), a->device_id) &&
             !strcmp(sb_str(manifest, "backup_id", ""), sb_str(b, "id", "")) &&
             same_save(manifest, sb_get(b, "manifest"));
    if (manifest)
        json_object_put(manifest);
    if (marker)
        json_object_put(marker);
    unlink(path);
    unlink(plain);
    return ok;
}
static bool good_version(sb_app *a, sb_store *store, json_object *all, const char *id, unsigned required) {
    unsigned present = 0;
    for (size_t i = 0; i < json_object_array_length(all); i++) {
        json_object *b = json_object_array_get_idx(all, i);
        if (strcmp(sb_str(b, "id", ""), id) ||
            strcmp(sb_str(b, "provider", ""), sb_str(store->config, "id", "")))
            continue;
        if (!owned_archive(a, store, b))
            return false;
        present |= !strcmp(sb_str(b, "representation", ""), "encrypted") ? 1u : 2u;
    }
    return (present & required) == required;
}
void sb_rotate(sb_app *a, json_object *config) {
    /* Rotation is deliberately unavailable to network adapters. Every deletion
     * revalidates archive ownership, current pin events and a newer good version. */
    pthread_mutex_lock(&a->mutex);
    json_object *all = sb_db_list(a, "backups");
    pthread_mutex_unlock(&a->mutex);
    json_object *providers = sb_get(config, "storage");
    for (size_t pindex = 0; pindex < json_object_array_length(providers); pindex++) {
        json_object *p = json_object_array_get_idx(providers, pindex);
        const char *type = sb_str(p, "type", "");
        if (strcmp(type, "local") && strcmp(type, "usb"))
            continue;
        int64_t limit = sb_num(p, "history", sb_num(config, "history", 5));
        if (limit < 1)
            continue;
        sb_store store;
        sb_error e = {0};
        if (sb_store_init(&store, p, &e))
            continue;
        const char *choice = sb_str(p, "representation", "inherit");
        if (!strcmp(choice, "inherit"))
            choice = sb_str(config, "representation", "both");
        unsigned required = !strcmp(choice, "both") ? 3u : !strcmp(choice, "encrypted") ? 1u : 2u;
        for (size_t i = 0; i < json_object_array_length(all); i++) {
            json_object *candidate = json_object_array_get_idx(all, i), *cm = sb_get(candidate, "manifest");
            if (strcmp(sb_str(candidate, "provider", ""), sb_str(p, "id", "")) ||
                strcmp(sb_str(cm, "device_id", ""), sb_str(config, "device_id", "")))
                continue;
            const char *id = sb_str(candidate, "id", "");
            bool prior = false;
            for (size_t k = 0; k < i; k++) {
                json_object *b = json_object_array_get_idx(all, k);
                if (!strcmp(sb_str(b, "provider", ""), sb_str(p, "id", "")) &&
                    !strcmp(sb_str(b, "id", ""), id))
                    prior = true;
            }
            if (prior)
                continue;
            char parent[1024];
            snprintf(parent, sizeof(parent), "%s", sb_str(candidate, "key", ""));
            char *slash = strrchr(parent, '/');
            if (!slash)
                continue;
            *slash = 0;
            if (pinned_on_disk(a, &store, parent, id))
                continue;
            int64_t newer = 0;
            bool has_good_newer = false;
            const char *last = "";
            for (size_t k = 0; k < i; k++) {
                json_object *b = json_object_array_get_idx(all, k);
                if (strcmp(sb_str(b, "provider", ""), sb_str(p, "id", "")) ||
                    !same_save(cm, sb_get(b, "manifest")) || !strcmp(sb_str(b, "id", ""), last) ||
                    sb_num(b, "created", 0) <= sb_num(candidate, "created", 0))
                    continue;
                last = sb_str(b, "id", "");
                if (!pinned_on_disk(a, &store, parent, last))
                    newer++;
                if (!has_good_newer && good_version(a, &store, all, last, required))
                    has_good_newer = true;
            }
            if (newer < limit || !has_good_newer)
                continue;
            bool safe = true;
            for (size_t k = i; k < json_object_array_length(all); k++) {
                json_object *b = json_object_array_get_idx(all, k);
                if (!strcmp(sb_str(b, "id", ""), id) &&
                    !strcmp(sb_str(b, "provider", ""), sb_str(p, "id", "")) && !owned_archive(a, &store, b)) {
                    safe = false;
                    break;
                }
            }
            if (!safe)
                continue;
            for (size_t k = i; k < json_object_array_length(all); k++) {
                json_object *b = json_object_array_get_idx(all, k);
                if (strcmp(sb_str(b, "id", ""), id) || strcmp(sb_str(b, "provider", ""), sb_str(p, "id", "")))
                    continue;
                char marker[SB_PATH];
                snprintf(marker, sizeof(marker), "%s.commit.json", sb_str(b, "key", ""));
                if (sb_local_remove_managed(&store, marker, &e) ||
                    sb_local_remove_managed(&store, sb_str(b, "key", ""), &e)) {
                    safe = false;
                    break;
                }
            }
            if (safe) {
                pthread_mutex_lock(&a->mutex);
                sqlite3_stmt *s = NULL;
                if (sqlite3_prepare_v2(a->db, "DELETE FROM backups WHERE id=? AND provider=?", -1, &s,
                                       NULL) == SQLITE_OK) {
                    sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(s, 2, sb_str(p, "id", ""), -1, SQLITE_TRANSIENT);
                    sqlite3_step(s);
                }
                sqlite3_finalize(s);
                pthread_mutex_unlock(&a->mutex);
            }
        }
        sb_store_close(&store);
    }
    json_object_put(all);
}
