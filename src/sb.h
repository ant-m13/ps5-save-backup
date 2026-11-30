#ifndef SB_H
#define SB_H
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <pthread.h>
#include <stdatomic.h>
#include <json-c/json.h>
#include <sqlite3.h>

#ifndef SB_VERSION
#define SB_VERSION "unknown"
#endif
#define SB_PATH 2048
#define SB_CHUNK 65536
#define SB_MAX_FILES 4096
#define SB_MAX_JSON (1024 * 1024)
#define SB_MAX_BYTES (UINT64_C(64) * 1024 * 1024 * 1024)
typedef struct {
    char code[64];
    char detail[256];
} sb_error;
typedef struct {
    char root[SB_PATH], source[SB_PATH], bind[64], host[128];
    char device_id[65];
    unsigned port;
    bool fixture;
    bool recovery_block;
    int lock_fd, listen_fd;
    sqlite3 *db;
    json_object *config;
    pthread_mutex_t mutex;
    pthread_t worker;
    atomic_bool stop;
    char bootstrap[65];
    char session[65];
    uint64_t session_until, login_after;
    unsigned login_failures;
    json_object *import_preview;
    char import_token[65];
    uint64_t import_until;
} sb_app;
typedef struct {
    char path[SB_PATH];
    uint64_t size;
    int64_t mtime;
    char sha256[65];
} sb_file;
typedef struct {
    char user[65], title[32], slot[128], root[SB_PATH];
    sb_file *files;
    size_t count;
    uint64_t bytes;
    char fingerprint[65];
} sb_save;
typedef struct {
    sb_save *items;
    size_t count;
} sb_inventory;
typedef struct {
    json_object *config;
    void *native;
} sb_store;

int sb_fail(sb_error *e, const char *code, const char *detail);
int sb_path(char *out, size_t cap, const char *a, const char *b);
bool sb_relative(const char *p);
bool sb_id(const char *s);
int sb_mkdirs(const char *path, unsigned mode);
int sb_open_beneath(const char *root, const char *relative, int flags, unsigned mode, bool parents);
int sb_sync_parent(const char *path);
int sb_atomic_json(const char *path, json_object *j, sb_error *e);
json_object *sb_read_json(const char *path, sb_error *e);
json_object *sb_parse(const char *s, size_t n, sb_error *e);
const char *sb_str(json_object *j, const char *key, const char *fallback);
int64_t sb_num(json_object *j, const char *key, int64_t fallback);
bool sb_bool(json_object *j, const char *key, bool fallback);
json_object *sb_get(json_object *j, const char *key);
void sb_setstr(json_object *j, const char *k, const char *v);
void sb_setnum(json_object *j, const char *k, int64_t v);
void sb_setbool(json_object *j, const char *k, bool v);
int sb_random(char *hex, size_t bytes);
int sb_hash_file(const char *path, char out[65], uint64_t *size, sb_error *e);
int sb_hash_fd(int fd, char out[65], uint64_t *size, sb_error *e);
int sb_hash(const void *data, size_t len, char out[65]);
uint64_t sb_mono(void);
int sb_copy(const char *src, const char *dst, bool exclusive, sb_error *e);
void sb_log(const char *event, const char *id, const sb_error *e);
int sb_lock(const char *root, sb_error *e);
int sb_lock_probe(int fd, sb_error *e);

int sb_config_load(sb_app *app, sb_error *e);
int sb_config_save(sb_app *app, json_object *config, sb_error *e);
json_object *sb_config_public(json_object *config);
int sb_config_validate(json_object *j, sb_error *e);
int sb_password_set(json_object *j, const char *pass, sb_error *e);
bool sb_password_check(json_object *j, const char *pass);
json_object *sb_import_preview(sb_app *app, json_object *incoming, sb_error *e);
json_object *sb_import_preview_secret(sb_app *app, json_object *incoming, bool secrets, sb_error *e);
json_object *sb_settings_encrypt(sb_app *app, json_object *config, const char *password, sb_error *e);
json_object *sb_settings_decrypt(sb_app *app, json_object *envelope, const char *password, sb_error *e);
int sb_db_open(sb_app *app, sb_error *e);
int sb_db_exec(sb_app *app, const char *sql, sb_error *e);
json_object *sb_db_list(sb_app *app, const char *table);
int sb_enqueue(sb_app *app, const char *kind, json_object *request, char id[65], sb_error *e);
int sb_job_action(sb_app *app, const char *id, const char *action, sb_error *e);
void sb_job_state(sb_app *app, const char *id, const char *state, const char *code, unsigned done,
                  unsigned total);
bool sb_cancelled(sb_app *app, const char *id);

json_object *sb_platform_capabilities(sb_app *app);
int sb_scan(sb_app *app, sb_inventory *out, sb_error *e);
void sb_inventory_free(sb_inventory *inv);
json_object *sb_inventory_json(sb_inventory *inv);
int sb_save_collect(sb_save *save, sb_error *e);
int sb_platform_idle(sb_app *app, const sb_save *save, sb_error *e);
void sb_notify(const char *message);

json_object *sb_manifest(sb_app *app, sb_save *save, const char *id, const char *representation);
int sb_archive_create(sb_save *save, json_object *manifest, const char *path, sb_error *e);
int sb_archive_verify(const char *path, json_object **manifest, sb_error *e);
int sb_archive_extract(const char *path, const char *root, sb_error *e);
int sb_crypt_file(const char *in, const char *out, const char *password, bool decrypt, sb_error *e);

int sb_store_init(sb_store *s, json_object *config, sb_error *e);
void sb_store_close(sb_store *s);
int sb_store_put(sb_store *s, const char *key, const char *file, sb_error *e);
int sb_store_get(sb_store *s, const char *key, const char *file, sb_error *e);
int sb_store_get_limit(sb_store *s, const char *key, const char *file, uint64_t limit, sb_error *e);
int sb_store_stat(sb_store *s, const char *key, uint64_t *size, sb_error *e);
json_object *sb_store_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e);
int sb_store_mkdir(sb_store *s, const char *key, sb_error *e);
int sb_store_publish(sb_store *s, const char *tmp, const char *key, sb_error *e);
int sb_store_remove_temp(sb_store *s, const char *key, sb_error *e);
int sb_store_test(sb_app *app, json_object *config, sb_error *e);
int sb_local_op(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size, sb_error *e);
json_object *sb_local_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e);
int sb_smb_init(sb_store *s, sb_error *e);
void sb_smb_close(sb_store *s);
int sb_smb_op(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size, sb_error *e);
json_object *sb_smb_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e);
int sb_net_op(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size, sb_error *e);
json_object *sb_net_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e);
int sb_network_init(void);

void *sb_worker(void *arg);
int sb_backup(sb_app *app, const char *job, json_object *req, sb_error *e);
int sb_verify_job(sb_app *app, const char *job, json_object *req, sb_error *e);
int sb_reindex(sb_app *app, const char *job, json_object *req, sb_error *e);
int sb_pin(sb_app *app, const char *job, json_object *req, sb_error *e);
int sb_pin_record(sb_app *app, const char *provider, json_object *record, sb_error *e);
void sb_rotate(sb_app *app, json_object *config);
int sb_local_remove_managed(sb_store *store, const char *key, sb_error *e);
int sb_restore(sb_app *app, const char *job, json_object *req, sb_error *e);
int sb_restore_recover(sb_app *app, sb_error *e);
void sb_schedule(sb_app *app);
int sb_http_open(sb_app *app, sb_error *e);
void sb_http_serve(sb_app *app);
json_object *sb_api(sb_app *app, const char *method, const char *path, json_object *body, int *status);
json_object *sb_updates_check(sb_error *e);
int sb_updates_download(sb_app *app, const char *check_job, json_object **result, sb_error *e);
#endif
