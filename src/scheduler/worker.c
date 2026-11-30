#include "sb.h"
#include <string.h>
#include <unistd.h>
#include <time.h>

static json_object *next_job(sb_app *a, char id[65], char kind[32], unsigned *attempt) {
    sqlite3_stmt *s = NULL;
    json_object *request = NULL;
    if (sqlite3_prepare_v2(
            a->db,
            "SELECT id,kind,request,attempt FROM jobs WHERE (state='pending' OR (state IN "
            "('retry_wait','partial') AND due>0 AND due<=?)) AND cancel=0 ORDER BY created LIMIT 1",
            -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(s, 1, time(NULL));
        if (sqlite3_step(s) == SQLITE_ROW) {
            snprintf(id, 65, "%s", sqlite3_column_text(s, 0));
            snprintf(kind, 32, "%s", sqlite3_column_text(s, 1));
            const char *text = (const char *)sqlite3_column_text(s, 2);
            sb_error e = {0};
            request = sb_parse(text, strlen(text), &e);
            *attempt = (unsigned)sqlite3_column_int(s, 3);
        }
    }
    sqlite3_finalize(s);
    if (request) {
        s = NULL;
        if (sqlite3_prepare_v2(a->db, "UPDATE jobs SET state='running',attempt=attempt+1 WHERE id=?", -1, &s,
                               NULL) == SQLITE_OK) {
            sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
            sqlite3_step(s);
        }
        sqlite3_finalize(s);
    }
    return request;
}
static bool transient(const char *code) {
    return !strcmp(code, "network_timeout") || !strcmp(code, "network_transfer") ||
           !strcmp(code, "rate_limited") || !strcmp(code, "smb_connect") || !strcmp(code, "smb_transfer") ||
           !strcmp(code, "storage_unavailable") || !strcmp(code, "game_active") ||
           !strcmp(code, "yandex_async");
}
static int storage_test(sb_app *a, json_object *req, sb_error *e) {
    pthread_mutex_lock(&a->mutex);
    json_object *cfg = NULL;
    json_object_deep_copy(a->config, &cfg, NULL);
    pthread_mutex_unlock(&a->mutex);
    json_object *arr = sb_get(cfg, "storage"), *p = NULL;
    const char *id = sb_str(req, "provider", "");
    for (size_t i = 0; i < json_object_array_length(arr); i++) {
        json_object *v = json_object_array_get_idx(arr, i);
        if (!strcmp(id, sb_str(v, "id", ""))) {
            p = v;
            break;
        }
    }
    int r = p ? sb_store_test(a, p, e) : sb_fail(e, "provider_missing", "Connection missing");
    if (!r) {
        pthread_mutex_lock(&a->mutex);
        json_object *current = sb_get(a->config, "storage");
        for (size_t i = 0; i < json_object_array_length(current); i++) {
            json_object *v = json_object_array_get_idx(current, i);
            if (!strcmp(id, sb_str(v, "id", "")) &&
                !strcmp(json_object_to_json_string(v), json_object_to_json_string(p))) {
                sb_setbool(p, "tested", true);
                r = sb_config_save(a, cfg, e);
                break;
            }
        }
        pthread_mutex_unlock(&a->mutex);
    }
    json_object_put(cfg);
    return r;
}
static int update_check(sb_app *a, const char *id, json_object *request, bool downloading, sb_error *e) {
    json_object *result = NULL;
    if (downloading) {
        if (sb_updates_download(a, sb_str(request, "check_job", ""), &result, e))
            return -1;
    } else
        result = sb_updates_check(e);
    if (!result)
        return -1;
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    int r = -1;
    if (sqlite3_prepare_v2(a->db, "INSERT OR REPLACE INTO job_results(id,result) VALUES(?,?)", -1, &s,
                           NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, json_object_to_json_string_ext(result, JSON_C_TO_STRING_PLAIN), -1,
                          SQLITE_TRANSIENT);
        r = sqlite3_step(s) == SQLITE_DONE ? 0 : -1;
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    json_object_put(result);
    return r;
}
void *sb_worker(void *arg) {
    sb_app *a = arg;
    while (!atomic_load(&a->stop)) {
        char id[65] = {0}, kind[32] = {0};
        unsigned attempt = 0;
        pthread_mutex_lock(&a->mutex);
        json_object *req = next_job(a, id, kind, &attempt);
        pthread_mutex_unlock(&a->mutex);
        if (!req) {
            sb_schedule(a);
            struct timespec t = {0, 200000000};
            nanosleep(&t, NULL);
            continue;
        }
        sb_error e = {0};
        int r = !strcmp(kind, "backup")             ? sb_backup(a, id, req, &e)
                : !strcmp(kind, "verify")           ? sb_verify_job(a, id, req, &e)
                : !strcmp(kind, "reindex")          ? sb_reindex(a, id, req, &e)
                : !strcmp(kind, "restore")          ? sb_restore(a, id, req, &e)
                : !strcmp(kind, "pin")              ? sb_pin(a, id, req, &e)
                : !strcmp(kind, "updates_check")    ? update_check(a, id, req, false, &e)
                : !strcmp(kind, "updates_download") ? update_check(a, id, req, true, &e)
                : !strcmp(kind, "storage_test")     ? storage_test(a, req, &e)
                                                    : sb_fail(&e, "job_kind", "Unsupported job kind");
        if (sb_cancelled(a, id))
            sb_job_state(a, id, "cancelled", "cancelled", 0, 0);
        else if (r != 0) {
            bool retry = transient(e.code) && attempt < 5;
            if (r < 0)
                sb_job_state(a, id,
                             retry ? "retry_wait"
                             : !strncmp(e.code, "native_", 7) || !strcmp(e.code, "destination_changed")
                                 ? "blocked"
                                 : "failed",
                             e.code, 0, 0);
            if (retry) {
                pthread_mutex_lock(&a->mutex);
                sqlite3_stmt *s = NULL;
                unsigned delay = (1u << attempt) * 30;
                char jitter[3];
                sb_random(jitter, 1);
                unsigned extra = (unsigned char)jitter[0] % 17;
                if (sqlite3_prepare_v2(a->db, "UPDATE jobs SET due=? WHERE id=?", -1, &s, NULL) ==
                    SQLITE_OK) {
                    sqlite3_bind_int64(s, 1, time(NULL) + (time_t)delay + extra);
                    sqlite3_bind_text(s, 2, id, -1, SQLITE_TRANSIENT);
                    sqlite3_step(s);
                }
                sqlite3_finalize(s);
                pthread_mutex_unlock(&a->mutex);
            }
        } else if (r == 0 && strcmp(kind, "backup"))
            sb_job_state(a, id, "complete", "", 1, 1);
        sb_log(r < 0 ? "job_failed" : r > 0 ? "job_partial" : "job_complete", id, *e.code ? &e : NULL);
        json_object_put(req);
    }
    return NULL;
}
void sb_schedule(sb_app *a) {
    static uint64_t next = 0;
    static bool started = false;
    uint64_t now = sb_mono();
    pthread_mutex_lock(&a->mutex);
    if (!sb_bool(a->config, "setup_complete", false) || sb_bool(a->config, "paused", false)) {
        pthread_mutex_unlock(&a->mutex);
        return;
    }
    bool startup = !started && sb_bool(a->config, "startup", true);
    if (!started) {
        started = true;
        next = now + (uint64_t)sb_num(a->config, "interval_minutes", 60) * 60000;
    }
    bool scheduled = sb_bool(a->config, "schedule", false) && now >= next;
    if (startup || scheduled) {
        next = now + (uint64_t)sb_num(a->config, "interval_minutes", 60) * 60000;
        sqlite3_stmt *s = NULL;
        bool pending = false;
        if (sqlite3_prepare_v2(a->db,
                               "SELECT 1 FROM jobs WHERE kind='backup' AND state IN "
                               "('pending','running','retry_wait') LIMIT 1",
                               -1, &s, NULL) == SQLITE_OK)
            pending = sqlite3_step(s) == SQLITE_ROW;
        sqlite3_finalize(s);
        if (!pending) {
            json_object *req = json_object_new_object();
            sb_setstr(req, "mode", sb_bool(a->config, "changed_only", true) ? "changed" : "all");
            sb_setstr(req, "trigger", startup ? "startup" : "schedule");
            char id[65];
            sb_error e = {0};
            sb_enqueue(a, "backup", req, id, &e);
            json_object_put(req);
        }
    }
    pthread_mutex_unlock(&a->mutex);
}
