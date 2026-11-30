#include "sb.h"
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

int sb_db_exec(sb_app *a, const char *sql, sb_error *e) {
    return sqlite3_exec(a->db, sql, NULL, NULL, NULL) == SQLITE_OK
               ? 0
               : sb_fail(e, "database", "Database operation failed");
}
int sb_db_open(sb_app *a, sb_error *e) {
    char p[SB_PATH];
    sb_path(p, sizeof(p), a->root, "state.db");
    struct stat st;
    if (lstat(p, &st) == 0 && (!S_ISREG(st.st_mode) || st.st_nlink != 1))
        return sb_fail(e, "database_path", "Unsafe database path");
    if (sqlite3_open_v2(p, &a->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        NULL) != SQLITE_OK)
        return sb_fail(e, "database_open", "Cannot open state database");
    chmod(p, 0600);
    sqlite3_busy_timeout(a->db, 3000);
    if (sb_db_exec(a, "PRAGMA journal_mode=DELETE; PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON;", e))
        return -1;
    sqlite3_stmt *check = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(a->db, "PRAGMA quick_check", -1, &check, NULL) == SQLITE_OK &&
        sqlite3_step(check) == SQLITE_ROW)
        ok = !strcmp((const char *)sqlite3_column_text(check, 0), "ok");
    sqlite3_finalize(check);
    if (!ok)
        return sb_fail(e, "database_corrupt",
                       "Database integrity check failed; preserve archives and rebuild index");
    check = NULL;
    int schema = -1;
    if (sqlite3_prepare_v2(a->db, "PRAGMA user_version", -1, &check, NULL) == SQLITE_OK &&
        sqlite3_step(check) == SQLITE_ROW)
        schema = sqlite3_column_int(check, 0);
    sqlite3_finalize(check);
    if (schema < 0 || schema > 2)
        return sb_fail(e, "database_schema", "Unsupported database schema; state was not migrated");
    return sb_db_exec(
        a,
        "BEGIN IMMEDIATE;"
        "CREATE TABLE IF NOT EXISTS jobs(id TEXT PRIMARY KEY,kind TEXT NOT NULL,request TEXT NOT NULL,state "
        "TEXT NOT NULL,code TEXT NOT NULL DEFAULT '',done INTEGER NOT NULL DEFAULT 0,total INTEGER NOT NULL "
        "DEFAULT 0,created INTEGER NOT NULL,attempt INTEGER NOT NULL DEFAULT 0,due INTEGER NOT NULL DEFAULT "
        "0,cancel INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE IF NOT EXISTS backups(id TEXT NOT NULL,provider TEXT NOT NULL,representation TEXT NOT "
        "NULL,key TEXT NOT NULL,sha256 TEXT NOT NULL,fingerprint TEXT NOT NULL,manifest TEXT NOT "
        "NULL,created INTEGER NOT NULL,verified INTEGER NOT NULL,pinned INTEGER NOT NULL DEFAULT 0,PRIMARY "
        "KEY(id,provider,representation));"
        "CREATE TABLE IF NOT EXISTS deliveries(id TEXT NOT NULL,provider TEXT NOT NULL,representation TEXT "
        "NOT NULL,state TEXT NOT NULL,staging TEXT NOT NULL,key TEXT NOT NULL,sha256 TEXT NOT NULL,PRIMARY "
        "KEY(id,provider,representation));"
        "CREATE TABLE IF NOT EXISTS restores(id TEXT PRIMARY KEY,phase TEXT NOT NULL,request TEXT NOT "
        "NULL,safety TEXT NOT NULL DEFAULT '');"
        "CREATE TABLE IF NOT EXISTS destinations(id TEXT PRIMARY KEY,identity TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS pins(id TEXT NOT NULL,provider TEXT NOT NULL,revision INTEGER NOT "
        "NULL,pinned INTEGER NOT NULL,PRIMARY KEY(id,provider));"
        "CREATE TABLE IF NOT EXISTS job_results(id TEXT PRIMARY KEY,result TEXT NOT NULL);"
        "PRAGMA user_version=2;"
        "UPDATE jobs SET state='pending',code='interrupted' WHERE state IN ('running','partial');"
        "COMMIT;",
        e);
}
json_object *sb_db_list(sb_app *a, const char *table) {
    const char *sql =
        !strcmp(table, "jobs")
            ? "SELECT jobs.id,kind,state,code,done,total,created,attempt,due,job_results.result FROM jobs "
              "LEFT JOIN job_results ON jobs.id=job_results.id ORDER BY created DESC LIMIT 200"
            : "SELECT id,provider,representation,key,sha256,fingerprint,manifest,created,verified,pinned "
              "FROM backups ORDER BY created DESC LIMIT 1000";
    sqlite3_stmt *s = NULL;
    json_object *arr = json_object_new_array();
    if (sqlite3_prepare_v2(a->db, sql, -1, &s, NULL) != SQLITE_OK)
        return arr;
    while (sqlite3_step(s) == SQLITE_ROW) {
        json_object *j = json_object_new_object();
        for (int i = 0; i < sqlite3_column_count(s); i++) {
            const char *k = sqlite3_column_name(s, i);
            if (sqlite3_column_type(s, i) == SQLITE_INTEGER)
                sb_setnum(j, k, sqlite3_column_int64(s, i));
            else {
                const char *v = (const char *)sqlite3_column_text(s, i);
                if (!strcmp(k, "manifest") || !strcmp(k, "result")) {
                    sb_error e = {0};
                    json_object *m = v ? sb_parse(v, strlen(v), &e) : NULL;
                    if (m) {
                        if (!strcmp(k, "manifest")) {
                            json_object *summary = json_object_new_object();
                            const char *fields[] = {
                                "schema",      "backup_id",      "created",   "device_id", "user_id",
                                "account_id",  "title_id",       "game_name", "save_id",   "representation",
                                "fingerprint", "native_profile", "fixture"};
                            for (size_t field = 0; field < sizeof(fields) / sizeof(*fields); field++) {
                                json_object *value = sb_get(m, fields[field]);
                                if (value)
                                    json_object_object_add(summary, fields[field], json_object_get(value));
                            }
                            json_object_put(m);
                            m = summary;
                        }
                        json_object_object_add(j, k, m);
                    }
                } else
                    sb_setstr(j, k, v ? v : "");
            }
        }
        json_object_array_add(arr, j);
    }
    sqlite3_finalize(s);
    return arr;
}
int sb_enqueue(sb_app *a, const char *kind, json_object *req, char id[65], sb_error *e) {
    sqlite3_stmt *count = NULL;
    if (sqlite3_prepare_v2(
            a->db, "SELECT count(*) FROM jobs WHERE state IN ('pending','running','retry_wait','partial')",
            -1, &count, NULL) != SQLITE_OK)
        return sb_fail(e, "database", "Cannot check queue capacity");
    int queued = sqlite3_step(count) == SQLITE_ROW ? sqlite3_column_int(count, 0) : 64;
    sqlite3_finalize(count);
    if (queued >= 64)
        return sb_fail(e, "queue_full", "Operation queue is full (64 active jobs)");
    if (sb_random(id, 16))
        return sb_fail(e, "random", "Cannot generate job ID");
    sqlite3_stmt *s = NULL;
    const char *json = json_object_to_json_string_ext(req, JSON_C_TO_STRING_PLAIN);
    if (strlen(json) > 65536)
        return sb_fail(e, "request_limit", "Job request too large");
    if (sqlite3_prepare_v2(a->db, "INSERT INTO jobs(id,kind,request,state,created) VALUES(?,?,?,'pending',?)",
                           -1, &s, NULL) != SQLITE_OK)
        return sb_fail(e, "database", "Cannot prepare job");
    sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(s, 3, json, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 4, time(NULL));
    int r = sqlite3_step(s);
    sqlite3_finalize(s);
    return r == SQLITE_DONE ? 0 : sb_fail(e, "database", "Cannot persist job");
}
void sb_job_state(sb_app *a, const char *id, const char *state, const char *code, unsigned done,
                  unsigned total) {
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(a->db, "UPDATE jobs SET state=?,code=?,done=?,total=? WHERE id=?", -1, &s, NULL) ==
        SQLITE_OK) {
        sqlite3_bind_text(s, 1, state, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, code, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(s, 3, done);
        sqlite3_bind_int64(s, 4, total);
        sqlite3_bind_text(s, 5, id, -1, SQLITE_TRANSIENT);
        sqlite3_step(s);
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
}
bool sb_cancelled(sb_app *a, const char *id) {
    if (atomic_load(&a->stop))
        return true;
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    bool cancel = false;
    if (sqlite3_prepare_v2(a->db, "SELECT cancel FROM jobs WHERE id=?", -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW)
            cancel = sqlite3_column_int(s, 0) != 0;
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    return cancel;
}
int sb_job_action(sb_app *a, const char *id, const char *action, sb_error *e) {
    if (!sb_id(id))
        return sb_fail(e, "job_id", "Invalid job ID");
    const char *sql =
        !strcmp(action, "cancel")  ? "UPDATE jobs SET cancel=1,state=CASE WHEN state='running' THEN state "
                                     "ELSE 'cancelled' END WHERE id=? AND state!='complete'"
        : !strcmp(action, "retry") ? "UPDATE jobs SET cancel=0,state='pending',code='',due=0 WHERE id=? AND "
                                     "state IN ('failed','blocked','cancelled','retry_wait','partial')"
                                   : NULL;
    if (!sql)
        return sb_fail(e, "job_action", "Unsupported action");
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(a->db, sql, -1, &s, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(s, 1, id, -1, SQLITE_TRANSIENT);
    int r = sqlite3_step(s), count = sqlite3_changes(a->db);
    sqlite3_finalize(s);
    return r == SQLITE_DONE && count ? 0 : sb_fail(e, "job_conflict", "Job cannot transition");
}
