#include "sb.h"
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <openssl/evp.h>
#include <openssl/crypto.h>

int sb_password_set(json_object *j, const char *pass, sb_error *e) {
    size_t n = strlen(pass);
    if (n < 8 || n > 256)
        return sb_fail(e, "password_length", "Use 8–256 bytes");
    char salt[33], hash[65];
    unsigned char key[32];
    if (sb_random(salt, 16) ||
        PKCS5_PBKDF2_HMAC(pass, (int)n, (unsigned char *)salt, 32, 600000, EVP_sha256(), 32, key) != 1)
        return sb_fail(e, "crypto_failed", "KDF failed");
    for (unsigned i = 0; i < 32; i++)
        snprintf(hash + i * 2, 3, "%02x", key[i]);
    OPENSSL_cleanse(key, sizeof(key));
    sb_setstr(j, "password_salt", salt);
    sb_setstr(j, "password_hash", hash);
    return 0;
}
bool sb_password_check(json_object *j, const char *pass) {
    const char *salt = sb_str(j, "password_salt", ""), *expected = sb_str(j, "password_hash", "");
    if (strlen(salt) != 32 || strlen(expected) != 64 || strlen(pass) > 256)
        return false;
    unsigned char key[32];
    char hash[65];
    if (PKCS5_PBKDF2_HMAC(pass, (int)strlen(pass), (unsigned char *)salt, 32, 600000, EVP_sha256(), 32,
                          key) != 1)
        return false;
    for (unsigned i = 0; i < 32; i++)
        snprintf(hash + i * 2, 3, "%02x", key[i]);
    OPENSSL_cleanse(key, sizeof(key));
    return CRYPTO_memcmp(hash, expected, 64) == 0;
}
int sb_config_validate(json_object *j, sb_error *e) {
    if (!json_object_is_type(j, json_type_object) || sb_num(j, "schema", 0) != 1 ||
        !sb_id(sb_str(j, "device_id", "")))
        return sb_fail(e, "config_schema", "Unsupported configuration schema/identity");
    int64_t port = sb_num(j, "port", 8083), interval = sb_num(j, "interval_minutes", 60),
            limit = sb_num(j, "history", 5);
    if (port < 1024 || port > 65535 || interval < 1 || interval > 525600 || limit < 0 || limit > 100000)
        return sb_fail(e, "config_range", "Invalid port, interval or history");
    const char *rep = sb_str(j, "representation", "both"), *auth = sb_str(j, "auth", "pending");
    if (strcmp(rep, "encrypted") && strcmp(rep, "decrypted") && strcmp(rep, "both"))
        return sb_fail(e, "representation", "Invalid representation");
    if (strcmp(auth, "pending") && strcmp(auth, "none") && strcmp(auth, "password"))
        return sb_fail(e, "auth_mode", "Invalid authentication mode");
    if (!strcmp(auth, "password") && strlen(sb_str(j, "password_hash", "")) != 64)
        return sb_fail(e, "password_required", "Password not configured");
    const char *language = sb_str(j, "language", "auto"), *theme = sb_str(j, "theme", "dark"),
               *ui_style = sb_str(j, "ui_style", "gaming");
    if ((strcmp(language, "auto") && strcmp(language, "ru") && strcmp(language, "en")) ||
        (strcmp(theme, "system") && strcmp(theme, "light") && strcmp(theme, "dark")) ||
        (strcmp(ui_style, "gaming") && strcmp(ui_style, "simple")) ||
        strlen(sb_str(j, "device_name", "")) > 128 || sb_num(j, "staging_limit_mb", 4096) < 16 ||
        sb_num(j, "staging_limit_mb", 4096) > 1048576 || sb_num(j, "verify_interval_hours", 0) < 0 ||
        sb_num(j, "verify_interval_hours", 0) > 8760)
        return sb_fail(e, "config_range", "Invalid preferences or resource limits");
    json_object *excluded = sb_get(j, "excluded");
    if (excluded) {
        if (!json_object_is_type(excluded, json_type_array) || json_object_array_length(excluded) > 512)
            return sb_fail(e, "config_exclusions", "Invalid exclusion list");
        for (size_t i = 0; i < json_object_array_length(excluded); i++) {
            json_object *v = json_object_array_get_idx(excluded, i);
            if (!v || !json_object_is_type(v, json_type_string) || !sb_id(json_object_get_string(v)))
                return sb_fail(e, "config_exclusions", "Invalid exclusion identifier");
        }
    }
    json_object *stores = sb_get(j, "storage");
    if (!stores || !json_object_is_type(stores, json_type_array) || json_object_array_length(stores) > 256)
        return sb_fail(e, "storage_limit", "Up to 256 connections within memory budget");
    for (size_t i = 0; i < json_object_array_length(stores); i++) {
        json_object *p = json_object_array_get_idx(stores, i);
        const char *id = sb_str(p, "id", "");
        if (!sb_id(id) || strlen(sb_str(p, "name", "")) > 128)
            return sb_fail(e, "provider_invalid", "Invalid connection identity");
        for (size_t k = 0; k < i; k++)
            if (!strcmp(id, sb_str(json_object_array_get_idx(stores, k), "id", "")))
                return sb_fail(e, "provider_duplicate", "Duplicate provider ID");
        const char *r = sb_str(p, "representation", "inherit");
        if (strcmp(r, "inherit") && strcmp(r, "both") && strcmp(r, "encrypted") && strcmp(r, "decrypted"))
            return sb_fail(e, "representation", "Invalid connection representation");
        sb_store s = {0};
        if (sb_store_init(&s, p, e))
            return -1;
        sb_store_close(&s);
    }
    return 0;
}
int sb_config_load(sb_app *a, sb_error *e) {
    char p[SB_PATH];
    if (sb_path(p, sizeof(p), a->root, "config.json"))
        return -1;
    if (access(p, F_OK) == 0) {
        a->config = sb_read_json(p, e);
        if (!a->config)
            return -1;
        return sb_config_validate(a->config, e);
    }
    if (errno != ENOENT)
        return sb_fail(e, "config_access", "Cannot access configuration");
    json_object *j = json_object_new_object();
    char id[33];
    if (sb_random(id, 16)) {
        json_object_put(j);
        return -1;
    }
    sb_setnum(j, "schema", 1);
    sb_setstr(j, "device_id", id);
    sb_setstr(j, "device_name", "PS5");
    sb_setnum(j, "port", 8083);
    sb_setstr(j, "language", "auto");
    sb_setstr(j, "theme", "dark");
    sb_setstr(j, "ui_style", "gaming");
    sb_setstr(j, "representation", "both");
    sb_setnum(j, "history", 5);
    sb_setnum(j, "interval_minutes", 60);
    sb_setnum(j, "verify_interval_hours", 0);
    sb_setnum(j, "staging_limit_mb", 4096);
    sb_setbool(j, "setup_complete", false);
    sb_setstr(j, "auth", "pending");
    sb_setbool(j, "startup", true);
    sb_setbool(j, "after_game", true);
    sb_setbool(j, "schedule", false);
    sb_setbool(j, "paused", false);
    sb_setbool(j, "changed_only", true);
    sb_setbool(j, "notifications", true);
    sb_setnum(j, "game_delay_seconds", 15);
    json_object_object_add(j, "storage", json_object_new_array());
    json_object_object_add(j, "excluded", json_object_new_array());
    a->config = j;
    return sb_atomic_json(p, j, e);
}
int sb_config_save(sb_app *a, json_object *j, sb_error *e) {
    if (sb_config_validate(j, e))
        return -1;
    if (strcmp(sb_str(a->config, "device_id", ""), sb_str(j, "device_id", "")))
        return sb_fail(e, "identity_change", "Device identity cannot change through settings");
    char p[SB_PATH], backup[SB_PATH];
    sb_path(p, sizeof(p), a->root, "config.json");
    sb_path(backup, sizeof(backup), a->root, "config.previous.json");
    if (sb_atomic_json(backup, a->config, e) || sb_atomic_json(p, j, e))
        return -1;
    json_object_put(a->config);
    a->config = json_object_get(j);
    return 0;
}
json_object *sb_config_public(json_object *config) {
    json_object *j = NULL;
    json_object_deep_copy(config, &j, NULL);
    if (!j)
        return NULL;
    json_object_object_del(j, "password_hash");
    json_object_object_del(j, "password_salt");
    json_object *stores = sb_get(j, "storage");
    for (size_t i = 0; stores && i < json_object_array_length(stores); i++) {
        json_object *p = json_object_array_get_idx(stores, i);
        const char *keys[] = {"password", "token", "archive_password"};
        for (unsigned k = 0; k < 3; k++) {
            char flag[64];
            snprintf(flag, sizeof(flag), "has_%s", keys[k]);
            sb_setbool(p, flag, *sb_str(p, keys[k], ""));
            json_object_object_del(p, keys[k]);
        }
    }
    return j;
}
