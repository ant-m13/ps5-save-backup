#include "sb.h"
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <openssl/evp.h>
#include <openssl/crypto.h>

json_object *sb_import_preview(sb_app *a, json_object *incoming, sb_error *e) {
    return sb_import_preview_secret(a, incoming, false, e);
}
json_object *sb_import_preview_secret(sb_app *a, json_object *incoming, bool with_secrets, sb_error *e) {
    if (!incoming || !json_object_is_type(incoming, json_type_object) || sb_num(incoming, "schema", 0) != 1) {
        sb_fail(e, "import_schema", "Unsupported settings export");
        return NULL;
    }
    json_object *proposal = NULL;
    json_object_deep_copy(a->config, &proposal, NULL);
    if (!proposal)
        return NULL;
    const char *keys[] = {"device_name",      "language",         "theme",
                          "ui_style",         "representation",   "history",
                          "interval_minutes", "staging_limit_mb", "excluded"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
        json_object *v = sb_get(incoming, keys[i]);
        if (v)
            json_object_object_add(proposal, keys[i], json_object_get(v));
    }
    json_object *stores = sb_get(incoming, "storage"), *newstores = json_object_new_array();
    if (stores && !json_object_is_type(stores, json_type_array)) {
        json_object_put(proposal);
        json_object_put(newstores);
        sb_fail(e, "import_storage", "Expected storage array");
        return NULL;
    }
    for (size_t i = 0; stores && i < json_object_array_length(stores); i++) {
        json_object *p = json_object_array_get_idx(stores, i);
        const char *type = sb_str(p, "type", "");
        if (!strcmp(type, "local") || !strcmp(type, "usb"))
            continue;
        json_object *n = NULL;
        json_object_deep_copy(p, &n, NULL);
        if (!n)
            continue;
        char id[33];
        if (sb_random(id, 16)) {
            json_object_put(n);
            continue;
        }
        sb_setstr(n, "id", id);
        sb_setbool(n, "enabled", false);
        sb_setbool(n, "tested", false);
        const char *secrets[] = {"password",     "token",     "archive_password",
                                 "has_password", "has_token", "has_archive_password"};
        for (size_t k = with_secrets ? 3 : 0; k < 6; k++)
            json_object_object_del(n, secrets[k]);
        json_object_array_add(newstores, n);
    }
    json_object_object_add(proposal, "storage", newstores);
    sb_setbool(proposal, "startup", false);
    sb_setbool(proposal, "schedule", false);
    sb_setbool(proposal, "after_game", false);
    sb_setbool(proposal, "setup_complete", false);
    sb_setbool(proposal, "paused", true);
    if (sb_config_validate(proposal, e)) {
        json_object_put(proposal);
        return NULL;
    }
    return proposal;
}
static int transfer_paths(sb_app *a, char plain[SB_PATH], char cipher[SB_PATH]) {
    char random[33], leaf[128];
    if (sb_random(random, 16))
        return -1;
    snprintf(leaf, sizeof(leaf), "staging/settings-%s.json", random);
    if (sb_path(plain, SB_PATH, a->root, leaf))
        return -1;
    snprintf(leaf, sizeof(leaf), "staging/settings-%s.sbe", random);
    return sb_path(cipher, SB_PATH, a->root, leaf);
}
json_object *sb_settings_encrypt(sb_app *a, json_object *config, const char *password, sb_error *e) {
    json_object *settings = NULL;
    if (json_object_deep_copy(config, &settings, NULL))
        return NULL;
    json_object_object_del(settings, "password_hash");
    json_object_object_del(settings, "password_salt");
    json_object_object_del(settings, "device_id");
    sb_setstr(settings, "auth", "pending");
    sb_setbool(settings, "setup_complete", false);
    sb_setbool(settings, "startup", false);
    sb_setbool(settings, "schedule", false);
    json_object *document = json_object_new_object();
    sb_setstr(document, "kind", "PS5SaveBackupSettings");
    sb_setnum(document, "schema", 1);
    json_object_object_add(document, "settings", settings);
    if (strlen(json_object_to_json_string_ext(document, JSON_C_TO_STRING_PLAIN)) > 512 * 1024) {
        json_object_put(document);
        sb_fail(e, "settings_export_limit", "Protected settings limit is 512 KiB");
        return NULL;
    }
    char plain[SB_PATH], cipher[SB_PATH];
    if (transfer_paths(a, plain, cipher)) {
        json_object_put(document);
        return NULL;
    }
    int status = sb_atomic_json(plain, document, e);
    json_object_put(document);
    if (!status)
        status = sb_crypt_file(plain, cipher, password, false, e);
    json_object *result = NULL;
    if (!status) {
        int fd = open(cipher, O_RDONLY | O_NOFOLLOW);
        struct stat st;
        if (fd >= 0 && !fstat(fd, &st) && st.st_size > 40 && st.st_size <= 700 * 1024) {
            size_t size = (size_t)st.st_size, used = 0;
            unsigned char *data = malloc(size), *encoded = malloc(4 * ((size + 2) / 3) + 1);
            if (data && encoded) {
                while (used < size) {
                    ssize_t n = read(fd, data + used, size - used);
                    if (n <= 0)
                        break;
                    used += (size_t)n;
                }
                if (used == size) {
                    int n = EVP_EncodeBlock(encoded, data, (int)size);
                    result = json_object_new_object();
                    sb_setnum(result, "schema", 1);
                    sb_setstr(result, "format", "PS5SBK01");
                    sb_setstr(result, "content", "settings");
                    sb_setbool(result, "includes_secrets", true);
                    json_object_object_add(result, "payload", json_object_new_string_len((char *)encoded, n));
                }
            }
            free(data);
            free(encoded);
        }
        if (fd >= 0)
            close(fd);
    }
    unlink(plain);
    unlink(cipher);
    if (!result && !*e->code)
        sb_fail(e, "settings_export", "Protected export did not complete");
    return result;
}
json_object *sb_settings_decrypt(sb_app *a, json_object *envelope, const char *password, sb_error *e) {
    const char *encoded = sb_str(envelope, "payload", "");
    size_t length = strlen(encoded);
    if (sb_num(envelope, "schema", 0) != 1 || strcmp(sb_str(envelope, "format", ""), "PS5SBK01") ||
        strcmp(sb_str(envelope, "content", ""), "settings") || length < 88 || length > 1024 * 1024 - 1024 ||
        length % 4 ||
        strspn(encoded, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != length) {
        sb_fail(e, "settings_envelope", "Invalid protected settings envelope");
        return NULL;
    }
    for (size_t i = 0; i + 2 < length; i++)
        if (encoded[i] == '=') {
            sb_fail(e, "settings_envelope", "Invalid base64 padding");
            return NULL;
        }
    unsigned char *data = malloc(length / 4 * 3);
    if (!data)
        return NULL;
    int decoded = EVP_DecodeBlock(data, (const unsigned char *)encoded, (int)length);
    if (decoded < 0) {
        free(data);
        sb_fail(e, "settings_envelope", "Invalid base64");
        return NULL;
    }
    if (encoded[length - 1] == '=')
        decoded--;
    if (encoded[length - 2] == '=')
        decoded--;
    char plain[SB_PATH], cipher[SB_PATH];
    if (transfer_paths(a, plain, cipher)) {
        free(data);
        return NULL;
    }
    int fd = open(cipher, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600), status = -1;
    if (fd >= 0) {
        size_t used = 0;
        while (used < (size_t)decoded) {
            ssize_t n = write(fd, data + used, (size_t)decoded - used);
            if (n <= 0)
                break;
            used += (size_t)n;
        }
        status = used == (size_t)decoded && !fsync(fd) ? 0 : -1;
        if (close(fd))
            status = -1;
    }
    free(data);
    if (!status)
        status = sb_crypt_file(cipher, plain, password, true, e);
    json_object *document = status ? NULL : sb_read_json(plain, e), *settings = NULL;
    if (document && sb_num(document, "schema", 0) == 1 &&
        !strcmp(sb_str(document, "kind", ""), "PS5SaveBackupSettings")) {
        json_object *value = sb_get(document, "settings");
        if (value && json_object_is_type(value, json_type_object))
            settings = json_object_get(value);
    }
    if (document)
        json_object_put(document);
    unlink(plain);
    unlink(cipher);
    if (!settings && !*e->code)
        sb_fail(e, "settings_envelope", "Authenticated settings document is invalid");
    return settings;
}
