#include "sb.h"
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

int sb_store_init(sb_store *s, json_object *j, sb_error *e) {
    memset(s, 0, sizeof(*s));
    s->config = json_object_get(j);
    const char *type = sb_str(j, "type", "");
    if (!strcmp(type, "local") || !strcmp(type, "usb")) {
        const char *p = sb_str(j, "path", "");
        size_t n = strlen(p);
        if (*p != '/' || n < 6 || n > 1024 || strstr(p, "/../") || strstr(p, "/./") || strchr(p, '\\') ||
            !strcmp(p + n - 3, "/.."))
            goto invalid;
#ifdef SB_PS5
        if (!strcmp(type, "local") && strncmp(p, "/data/", 6))
            goto invalid;
        if (!strcmp(type, "usb") && strncmp(p, "/mnt/usb", 8))
            goto invalid;
#endif
        if (!strncmp(p, "/user", 5) || !strncmp(p, "/system", 7) || !strncmp(p, "/dev", 4) ||
            !strncmp(p, "/proc", 5))
            goto invalid;
    } else if (!strcmp(type, "smb")) {
        if (!*sb_str(j, "host", "") || !*sb_str(j, "share", "") || !*sb_str(j, "username", "") ||
            strchr(sb_str(j, "host", ""), '/'))
            goto invalid;
        const char *folder = sb_str(j, "folder", "");
        if (*folder && !sb_relative(folder))
            goto invalid;
        int64_t dialect = sb_num(j, "dialect", 0);
        if (dialect != 0 && dialect != 0x202 && dialect != 0x210 && dialect != 0x300 && dialect != 0x302 &&
            dialect != 0x311)
            goto invalid;
    } else if (!strcmp(type, "ftp") || !strcmp(type, "ftps") || !strcmp(type, "webdav")) {
        const char *url = sb_str(j, "url", "");
        const char *scheme = !strcmp(type, "ftp") ? "ftp://" : !strcmp(type, "ftps") ? "ftp://" : "https://";
        if (strncmp(url, scheme, strlen(scheme)) &&
            !(strcmp(type, "ftps") == 0 && !strncmp(url, "ftps://", 7)))
            goto invalid;
        if (strlen(url) > 1024 || strpbrk(url, "\r\n?#@"))
            goto invalid;
    } else if (!strcmp(type, "yandex")) {
        const char *folder = sb_str(j, "folder", "PS5SaveBackup");
        if (!sb_relative(folder))
            goto invalid;
    } else
        goto invalid;
    if (strlen(sb_str(j, "password", "")) > 1024 || strlen(sb_str(j, "token", "")) > 4096 ||
        strlen(sb_str(j, "username", "")) > 256)
        goto invalid;
    if (strpbrk(sb_str(j, "username", ""), "\r\n") || strpbrk(sb_str(j, "token", ""), "\r\n"))
        goto invalid;
    return 0;
invalid:
    sb_store_close(s);
    return sb_fail(e, "storage_config", "Invalid or unsafe connection configuration");
}
void sb_store_close(sb_store *s) {
    if (s->native)
        sb_smb_close(s);
    if (s->config)
        json_object_put(s->config);
    memset(s, 0, sizeof(*s));
}
static int operation(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size,
                     sb_error *e) {
    if (!sb_relative(key))
        return sb_fail(e, "storage_path", "Unsafe storage key");
    const char *type = sb_str(s->config, "type", "");
    if (!strcmp(type, "local") || !strcmp(type, "usb"))
        return sb_local_op(s, op, key, file, size, e);
    if (!strcmp(type, "smb"))
        return sb_smb_op(s, op, key, file, size, e);
    return sb_net_op(s, op, key, file, size, e);
}
int sb_store_put(sb_store *s, const char *key, const char *file, sb_error *e) {
    return operation(s, "put", key, file, NULL, e);
}
int sb_store_get(sb_store *s, const char *key, const char *file, sb_error *e) {
    return operation(s, "get", key, file, NULL, e);
}
int sb_store_get_limit(sb_store *s, const char *key, const char *file, uint64_t limit, sb_error *e) {
    sb_setnum(s->config, "_read_limit", (int64_t)limit);
    int r = sb_store_get(s, key, file, e);
    json_object_object_del(s->config, "_read_limit");
    return r;
}
int sb_store_stat(sb_store *s, const char *key, uint64_t *size, sb_error *e) {
    return operation(s, "stat", key, NULL, size, e);
}
int sb_store_mkdir(sb_store *s, const char *key, sb_error *e) {
    return operation(s, "mkdir", key, NULL, NULL, e);
}
int sb_store_publish(sb_store *s, const char *tmp, const char *key, sb_error *e) {
    if (!sb_relative(key))
        return sb_fail(e, "storage_path", "Unsafe publication key");
    return operation(s, "publish", tmp, key, NULL, e);
}
int sb_store_remove_temp(sb_store *s, const char *key, sb_error *e) {
    if (!strstr(key, ".pending-") && !strstr(key, ".probe-"))
        return sb_fail(e, "delete_policy", "Only temporary objects may be removed");
    return operation(s, "remove", key, NULL, NULL, e);
}
json_object *sb_store_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e) {
    if (!sb_relative(prefix)) {
        sb_fail(e, "storage_path", "Unsafe listing prefix");
        return NULL;
    }
    const char *type = sb_str(s->config, "type", "");
    if (!strcmp(type, "local") || !strcmp(type, "usb"))
        return sb_local_list(s, prefix, offset, e);
    if (!strcmp(type, "smb"))
        return sb_smb_list(s, prefix, offset, e);
    return sb_net_list(s, prefix, offset, e);
}
int sb_store_test(sb_app *a, json_object *config, sb_error *e) {
    sb_store s;
    if (sb_store_init(&s, config, e))
        return -1;
    char random[33], key[128], input[SB_PATH], output[SB_PATH], hash[65], actual[65];
    int r = -1;
    if (sb_random(random, 16))
        goto done;
    snprintf(key, sizeof(key), "PS5SaveBackup/.probe-%s", random);
    char name[80];
    snprintf(name, sizeof(name), "staging/probe-%s", random);
    sb_path(input, sizeof(input), a->root, name);
    snprintf(name, sizeof(name), "staging/probe-%s.read", random);
    sb_path(output, sizeof(output), a->root, name);
    int fd = open(input, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        goto done;
    bool written = write(fd, random, 32) == 32 && fsync(fd) == 0;
    close(fd);
    if (!written)
        goto cleanup;
    if (sb_store_mkdir(&s, "PS5SaveBackup", e) || sb_store_put(&s, key, input, e) ||
        sb_store_get(&s, key, output, e) || sb_hash_file(input, hash, NULL, e) ||
        sb_hash_file(output, actual, NULL, e) || strcmp(hash, actual))
        goto cleanup;
    r = sb_store_remove_temp(&s, key, e);
cleanup:
    unlink(input);
    unlink(output);
done:
    sb_store_close(&s);
    if (r && !*e->code)
        sb_fail(e, "storage_test", "Read/write/read-back test failed");
    return r;
}
