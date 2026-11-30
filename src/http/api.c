#include "sb.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static json_object *error_response(int *status, int code, const char *error) {
    *status = code;
    json_object *j = json_object_new_object();
    sb_setstr(j, "error", error);
    return j;
}
static bool contains(const char *const *list, size_t count, const char *key) {
    for (size_t i = 0; i < count; i++)
        if (!strcmp(list[i], key))
            return true;
    return false;
}
static int validate_job(json_object *body, sb_error *e) {
    json_object *selections = sb_get(body, "selections");
    if (selections) {
        if (!json_object_is_type(selections, json_type_array) || !json_object_array_length(selections) ||
            json_object_array_length(selections) > 512)
            return sb_fail(e, "job_selection", "Select at least one user/game pair within inventory limits");
        for (size_t i = 0; i < json_object_array_length(selections); i++) {
            json_object *pair = json_object_array_get_idx(selections, i);
            if (!json_object_is_type(pair, json_type_object) || !sb_id(sb_str(pair, "user", "")) ||
                !sb_id(sb_str(pair, "title", "")))
                return sb_fail(e, "job_selection", "Invalid user/game pair");
        }
    }
    const char *fields[] = {"users", "titles", "slots", "providers"};
    for (unsigned i = 0; i < 4; i++) {
        json_object *arr = sb_get(body, fields[i]);
        if (!arr)
            continue;
        if (!json_object_is_type(arr, json_type_array) || json_object_array_length(arr) > 512)
            return sb_fail(e, "job_selection", "Selection must be an array within the inventory limit");
        for (size_t k = 0; k < json_object_array_length(arr); k++) {
            json_object *v = json_object_array_get_idx(arr, k);
            if (!v || !json_object_is_type(v, json_type_string) || !sb_id(json_object_get_string(v)))
                return sb_fail(e, "job_selection", "Selection contains an invalid identifier");
        }
    }
    const char *rep = sb_str(body, "representation", "both");
    if (strcmp(rep, "both") && strcmp(rep, "encrypted") && strcmp(rep, "decrypted"))
        return sb_fail(e, "representation", "Invalid manual representation");
    return 0;
}
static json_object *merge_settings(sb_app *a, json_object *body, sb_error *e) {
    if (!body || !json_object_is_type(body, json_type_object)) {
        sb_fail(e, "settings_invalid", "Expected settings object");
        return NULL;
    }
    json_object *config = NULL;
    json_object_deep_copy(a->config, &config, NULL);
    if (!config)
        return NULL;
    const char *const allowed[] = {"device_name",
                                   "language",
                                   "theme",
                                   "ui_style",
                                   "representation",
                                   "history",
                                   "interval_minutes",
                                   "verify_interval_hours",
                                   "staging_limit_mb",
                                   "port",
                                   "startup",
                                   "after_game",
                                   "schedule",
                                   "paused",
                                   "changed_only",
                                   "notifications",
                                   "game_delay_seconds",
                                   "excluded"};
    json_object_object_foreach(body, key, value) {
        if (contains(allowed, sizeof(allowed) / sizeof(*allowed), key))
            json_object_object_add(config, key, json_object_get(value));
    }
    if (strlen(sb_str(config, "device_name", "")) > 128 || strlen(sb_str(config, "language", "")) > 8 ||
        strlen(sb_str(config, "theme", "")) > 8 || sb_num(config, "staging_limit_mb", 0) < 16 ||
        sb_num(config, "staging_limit_mb", 0) > 1048576) {
        json_object_put(config);
        sb_fail(e, "settings_invalid", "Invalid settings limits");
        return NULL;
    }
    return config;
}
static json_object *save_storage(sb_app *a, json_object *body, sb_error *e) {
    if (!body || !json_object_is_type(body, json_type_object))
        return NULL;
    json_object *config = NULL;
    json_object_deep_copy(a->config, &config, NULL);
    json_object *arr = sb_get(config, "storage"), *provider = NULL;
    size_t index = 0;
    const char *id = sb_str(body, "id", "");
    for (size_t i = 0; i < json_object_array_length(arr); i++) {
        json_object *p = json_object_array_get_idx(arr, i);
        if (!strcmp(id, sb_str(p, "id", ""))) {
            provider = p;
            index = i;
            break;
        }
    }
    json_object *next = json_object_new_object();
    const char *const allowed[] = {"name",       "type",      "path",           "url",     "host",
                                   "share",      "folder",    "username",       "domain",  "dialect",
                                   "encryption", "enabled",   "representation", "history", "interval_minutes",
                                   "schedule",   "custom_ca", "device"};
    json_object_object_foreach(body, k, v) {
        if (contains(allowed, sizeof(allowed) / sizeof(*allowed), k))
            json_object_object_add(next, k, json_object_get(v));
    }
    const char *secrets[] = {"password", "token", "archive_password"};
    for (unsigned i = 0; i < 3; i++) {
        json_object *v = sb_get(body, secrets[i]);
        if (v && json_object_is_type(v, json_type_string))
            json_object_object_add(next, secrets[i], json_object_get(v));
        else if (provider && !strcmp(sb_str(provider, "type", ""), sb_str(next, "type", "")) &&
                 sb_get(provider, secrets[i]))
            json_object_object_add(next, secrets[i], json_object_get(sb_get(provider, secrets[i])));
    }
    char newid[33];
    if (provider)
        sb_setstr(next, "id", id);
    else {
        if (sb_random(newid, 16)) {
            json_object_put(next);
            json_object_put(config);
            return NULL;
        }
        sb_setstr(next, "id", newid);
    }
    const char *type = sb_str(next, "type", "");
    if (!strcmp(type, "local") || !strcmp(type, "usb")) {
        const char *path = sb_str(next, "path", "");
        size_t state_len = strlen(a->root), source_len = strlen(a->source);
        char allowed[SB_PATH];
        sb_path(allowed, sizeof(allowed), a->root, "backups");
        bool overlaps_state =
            !strncmp(path, a->root, state_len) && (path[state_len] == 0 || path[state_len] == '/');
        bool in_backups = !strncmp(path, allowed, strlen(allowed)) &&
                          (path[strlen(allowed)] == 0 || path[strlen(allowed)] == '/');
        bool overlaps_source =
            a->fixture && source_len &&
            ((!strncmp(path, a->source, source_len) && (path[source_len] == 0 || path[source_len] == '/')) ||
             (!strncmp(a->source, path, strlen(path)) &&
              (a->source[strlen(path)] == 0 || a->source[strlen(path)] == '/')));
        if ((overlaps_state && !in_backups) || overlaps_source) {
            json_object_put(next);
            json_object_put(config);
            sb_fail(e, "storage_overlap", "Destination overlaps source or application state");
            return NULL;
        }
    }
    if (!strcmp(type, "usb")) {
        const char *root = sb_str(next, "path", "");
        struct stat st;
        char marker[SB_PATH];
        if (lstat(root, &st) || !S_ISDIR(st.st_mode) ||
            sb_path(marker, sizeof(marker), root, ".ps5-savebackup-volume.json")) {
            json_object_put(next);
            json_object_put(config);
            sb_fail(e, "usb_missing", "Choose an existing mounted USB directory");
            return NULL;
        }
        json_object *volume = NULL;
        if (access(marker, F_OK) == 0)
            volume = sb_read_json(marker, e);
        else {
            volume = json_object_new_object();
            char volume_id[33];
            sb_random(volume_id, 16);
            sb_setstr(volume, "id", volume_id);
            if (sb_atomic_json(marker, volume, e)) {
                json_object_put(volume);
                volume = NULL;
            }
        }
        if (!volume || !sb_id(sb_str(volume, "id", ""))) {
            if (volume)
                json_object_put(volume);
            json_object_put(next);
            json_object_put(config);
            return NULL;
        }
        sb_setstr(next, "volume_id", sb_str(volume, "id", ""));
        json_object_put(volume);
    }
    sb_setbool(next, "tested", false);
    if (provider)
        json_object_array_put_idx(arr, index, next);
    else
        json_object_array_add(arr, next);
    if (sb_config_save(a, config, e)) {
        json_object_put(config);
        return NULL;
    }
    json_object_put(config);
    return sb_config_public(a->config);
}
json_object *sb_api(sb_app *a, const char *method, const char *path, json_object *body, int *status) {
    sb_error e = {0};
    *status = 200;
    bool get = !strcmp(method, "GET"), post = !strcmp(method, "POST");
    /* The HTTP layer authenticates every request before entering this function. */
    pthread_mutex_lock(&a->mutex);
    if (a->import_preview && sb_mono() >= a->import_until) {
        json_object_put(a->import_preview);
        a->import_preview = NULL;
        *a->import_token = 0;
    }
    json_object *result = NULL;
    if (get && !strcmp(path, "/api/v1/status")) {
        result = json_object_new_object();
        sb_setstr(result, "version", SB_VERSION);
        sb_setstr(result, "state", "running");
        sb_setbool(result, "fixture", a->fixture);
        sb_setnum(result, "port", a->port);
        sb_setbool(result, "setup_complete", sb_bool(a->config, "setup_complete", false));
        sb_setbool(result, "paused", sb_bool(a->config, "paused", false));
        sb_setstr(result, "device_name", sb_str(a->config, "device_name", "PS5"));
        json_object_object_add(result, "capabilities", sb_platform_capabilities(a));
    } else if (get && !strcmp(path, "/api/v1/capabilities"))
        result = sb_platform_capabilities(a);
    else if (get && !strcmp(path, "/api/v1/settings"))
        result = sb_config_public(a->config);
    else if (get && !strcmp(path, "/api/v1/export")) {
        result = sb_config_public(a->config);
        json_object_object_del(result, "device_id");
        sb_setbool(result, "setup_complete", false);
        sb_setstr(result, "auth", "pending");
        sb_setbool(result, "startup", false);
        sb_setbool(result, "schedule", false);
    } else if (post && !strcmp(path, "/api/v1/export/protected")) {
        json_object *snapshot = NULL;
        json_object_deep_copy(a->config, &snapshot, NULL);
        pthread_mutex_unlock(&a->mutex);
        result = snapshot ? sb_settings_encrypt(a, snapshot, sb_str(body, "password", ""), &e) : NULL;
        if (snapshot)
            json_object_put(snapshot);
        return result ? result : error_response(status, 400, *e.code ? e.code : "settings_export");
    } else if (post && !strcmp(path, "/api/v1/import/preview")) {
        json_object *decoded = NULL;
        bool protected = sb_get(body, "protected") != NULL;
        if (protected) {
            pthread_mutex_unlock(&a->mutex);
            decoded = sb_settings_decrypt(a, sb_get(body, "protected"), sb_str(body, "password", ""), &e);
            pthread_mutex_lock(&a->mutex);
        }
        json_object *proposal =
            protected && !decoded
                ? NULL
                : sb_import_preview_secret(a, protected ? decoded : sb_get(body, "config"), protected, &e);
        if (decoded)
            json_object_put(decoded);
        if (proposal) {
            if (a->import_preview)
                json_object_put(a->import_preview);
            a->import_preview = proposal;
            sb_random(a->import_token, 32);
            a->import_until = sb_mono() + 300000;
            result = json_object_new_object();
            sb_setstr(result, "token", a->import_token);
            json_object_object_add(result, "settings", sb_config_public(proposal));
            sb_setstr(result, "warning",
                      "Network connections replace the current list and remain disabled; Local/USB paths are "
                      "omitted; device identity and interface protection stay local");
            sb_setbool(result, "includes_secrets", protected);
        }
    } else if (post && !strcmp(path, "/api/v1/import/confirm")) {
        if (!a->import_preview || sb_mono() > a->import_until ||
            strcmp(a->import_token, sb_str(body, "token", "")) || !sb_bool(body, "confirm", false))
            sb_fail(&e, "import_confirmation", "Preview expired or not confirmed");
        else if (!sb_config_save(a, a->import_preview, &e)) {
            result = sb_config_public(a->config);
            json_object_put(a->import_preview);
            a->import_preview = NULL;
            *a->import_token = 0;
        }
    } else if (get && !strcmp(path, "/api/v1/jobs"))
        result = sb_db_list(a, "jobs");
    else if (get && !strcmp(path, "/api/v1/backups"))
        result = sb_db_list(a, "backups");
    else if ((!strcmp(method, "PUT") || post) && !strcmp(path, "/api/v1/settings")) {
        json_object *config = merge_settings(a, body, &e);
        if (config) {
            if (!sb_config_save(a, config, &e))
                result = sb_config_public(a->config);
            json_object_put(config);
        }
    } else if (post && !strcmp(path, "/api/v1/storage"))
        result = save_storage(a, body, &e);
    else if (post && !strcmp(path, "/api/v1/setup")) {
        json_object *stores = sb_get(a->config, "storage");
        bool tested = false;
        for (size_t i = 0; i < json_object_array_length(stores); i++) {
            json_object *p = json_object_array_get_idx(stores, i);
            if (sb_bool(p, "tested", false) && sb_bool(p, "enabled", true))
                tested = true;
        }
        const char *auth = sb_str(body, "auth", "");
        if (!tested)
            sb_fail(&e, "storage_test_required", "Successfully test one enabled connection");
        else if (strcmp(auth, "none") && strcmp(auth, "password"))
            sb_fail(&e, "auth_choice_required", "Explicitly choose interface protection");
        else {
            json_object *config = NULL;
            json_object_deep_copy(a->config, &config, NULL);
            int r = 0;
            if (!strcmp(auth, "password"))
                r = sb_password_set(config, sb_str(body, "password", ""), &e);
            if (!r) {
                sb_setstr(config, "auth", auth);
                sb_setbool(config, "setup_complete", true);
                if (!sb_config_save(a, config, &e)) {
                    *a->bootstrap = 0;
                    result = sb_config_public(a->config);
                }
            }
            json_object_put(config);
        }
    } else if (post && !strcmp(path, "/api/v1/pin")) {
        char id[65];
        if (body && !sb_enqueue(a, "pin", body, id, &e)) {
            result = json_object_new_object();
            sb_setstr(result, "id", id);
            *status = 202;
        }
    } else if (post && !strcmp(path, "/api/v1/jobs/action")) {
        if (!sb_job_action(a, sb_str(body, "id", ""), sb_str(body, "action", ""), &e))
            result = json_object_new_object();
    } else if (post && (!strcmp(path, "/api/v1/backup") || !strcmp(path, "/api/v1/verify") ||
                        !strcmp(path, "/api/v1/reindex") || !strcmp(path, "/api/v1/restore") ||
                        !strcmp(path, "/api/v1/storage/test"))) {
        const char *kind = !strcmp(path, "/api/v1/backup")    ? "backup"
                           : !strcmp(path, "/api/v1/verify")  ? "verify"
                           : !strcmp(path, "/api/v1/reindex") ? "reindex"
                           : !strcmp(path, "/api/v1/restore") ? "restore"
                                                              : "storage_test";
        if (!body)
            body = json_object_new_object();
        else
            json_object_get(body);
        json_object_object_del(body, "plan");
        json_object_object_del(body, "target");
        json_object_object_del(body, "prepared");
        json_object_object_del(body, "previous");
        if (validate_job(body, &e)) {
            /* Keep invalid requests out of the persistent worker queue. */
        } else if (!strcmp(kind, "restore") && (!a->fixture || !sb_bool(body, "confirm", false)))
            sb_fail(&e, "native_restore_unverified", "Native restore disabled pending hardware acceptance");
        else if (!strcmp(kind, "backup") && !a->fixture)
            sb_fail(&e, "native_snapshot_unverified", "No hardware-verified native snapshot profile");
        else {
            char id[65];
            if (!sb_enqueue(a, kind, body, id, &e)) {
                result = json_object_new_object();
                sb_setstr(result, "id", id);
                *status = 202;
            }
        }
        json_object_put(body);
    } else if (get && !strcmp(path, "/api/v1/games")) {
        pthread_mutex_unlock(&a->mutex);
        sb_inventory inv = {0};
        if (!sb_scan(a, &inv, &e)) {
            result = sb_inventory_json(&inv);
            sb_inventory_free(&inv);
        }
        if (!result)
            result = error_response(status, 503, *e.code ? e.code : "discovery_failed");
        return result;
    } else if (post && !strcmp(path, "/api/v1/restore/plan")) {
        result = json_object_new_object();
        sb_setbool(result, "available", a->fixture);
        sb_setbool(result, "safety_copy_required", true);
        sb_setbool(result, "confirmation_required", true);
        sb_setstr(result, "reason", a->fixture ? "synthetic_data_only" : "native_restore_unverified");
    } else if (get && !strcmp(path, "/api/v1/logs")) {
        result = json_object_new_object();
        sb_setstr(
            result, "message",
            "Diagnostic events are written to the loader console; no secret-bearing request data is logged");
    } else if (post && !strcmp(path, "/api/v1/updates/download")) {
        char id[65];
        if (body && !sb_enqueue(a, "updates_download", body, id, &e)) {
            result = json_object_new_object();
            sb_setstr(result, "id", id);
            *status = 202;
        }
    } else if (post && !strcmp(path, "/api/v1/updates/check")) {
        json_object *req = json_object_new_object();
        char id[65];
        if (!sb_enqueue(a, "updates_check", req, id, &e)) {
            result = json_object_new_object();
            sb_setstr(result, "id", id);
            *status = 202;
        }
        json_object_put(req);
    } else
        result = error_response(status, 404, "not_found");
    if (!result)
        result = error_response(status, 400, *e.code ? e.code : "invalid_request");
    pthread_mutex_unlock(&a->mutex);
    return result;
}
