#include "sb.h"
#include <archive.h>
#include <archive_entry.h>
#include <openssl/evp.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

json_object *sb_manifest(sb_app *a, sb_save *s, const char *id, const char *representation) {
    json_object *m = json_object_new_object(), *files = json_object_new_array();
    sb_setnum(m, "schema", 1);
    sb_setstr(m, "application", "PS5 SaveBackup");
    sb_setstr(m, "app_version", SB_VERSION);
    sb_setstr(m, "backup_id", id);
    sb_setnum(m, "created", time(NULL));
    sb_setstr(m, "device_id", a->device_id);
    sb_setstr(m, "user_id", s->user);
    json_object_object_add(m, "account_id", NULL);
    sb_setstr(m, "title_id", s->title);
    sb_setstr(m, "game_name", s->title);
    sb_setstr(m, "save_id", s->slot);
    sb_setstr(m, "representation", representation);
    sb_setstr(m, "fingerprint", s->fingerprint);
    sb_setstr(m, "native_profile", a->fixture ? "synthetic-v1" : "unverified");
    sb_setbool(m, "fixture", a->fixture);
    for (size_t i = 0; i < s->count; i++) {
        json_object *f = json_object_new_object();
        sb_setstr(f, "path", s->files[i].path);
        sb_setnum(f, "size", (int64_t)s->files[i].size);
        sb_setnum(f, "mtime", s->files[i].mtime);
        sb_setstr(f, "sha256", s->files[i].sha256);
        json_object_array_add(files, f);
    }
    json_object_object_add(m, "files", files);
    return m;
}
static int add_header(struct archive *a, const char *name, uint64_t size, int64_t mtime) {
    struct archive_entry *entry = archive_entry_new();
    if (!entry)
        return -1;
    archive_entry_set_pathname(entry, name);
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0600);
    archive_entry_set_size(entry, (la_int64_t)size);
    archive_entry_set_mtime(entry, (time_t)mtime, 0);
    int r = archive_write_header(a, entry);
    archive_entry_free(entry);
    return r == ARCHIVE_OK ? 0 : -1;
}
int sb_archive_create(sb_save *s, json_object *m, const char *path, sb_error *e) {
    const char *text = json_object_to_json_string_ext(m, JSON_C_TO_STRING_PLAIN);
    size_t mlen = strlen(text);
    if (mlen > SB_MAX_JSON)
        return sb_fail(e, "manifest_limit", "Manifest too large");
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return sb_fail(e, "archive_create", "Cannot create archive");
    struct archive *a = archive_write_new();
    int r = -1;
    if (!a)
        goto done;
    if (archive_write_set_format_zip(a) != ARCHIVE_OK ||
        archive_write_set_options(a, "zip:compression=store") != ARCHIVE_OK ||
        archive_write_open_fd(a, fd) != ARCHIVE_OK)
        goto done;
    if (add_header(a, "manifest.json", mlen, time(NULL)) ||
        archive_write_data(a, text, mlen) != (la_ssize_t)mlen)
        goto done;
    for (size_t i = 0; i < s->count; i++) {
        sb_file *f = &s->files[i];
        char name[SB_PATH];
        if (sb_path(name, sizeof(name), "data", f->path))
            goto done;
        int input = sb_open_beneath(s->root, f->path, O_RDONLY, 0, false);
        if (input < 0)
            goto done;
        struct stat before, after;
        if (fstat(input, &before) || !S_ISREG(before.st_mode) || before.st_nlink != 1 ||
            (uint64_t)before.st_size != f->size) {
            close(input);
            goto done;
        }
        if (add_header(a, name, f->size, f->mtime)) {
            close(input);
            goto done;
        }
        unsigned char buf[SB_CHUNK];
        uint64_t total = 0;
        ssize_t n;
        int ok = 1;
        while ((n = read(input, buf, sizeof(buf))) > 0) {
            total += (uint64_t)n;
            if (total > f->size || archive_write_data(a, buf, (size_t)n) != n) {
                ok = 0;
                break;
            }
        }
        if (n < 0 || total != f->size || fstat(input, &after) || before.st_size != after.st_size ||
            before.st_mtime != after.st_mtime)
            ok = 0;
        close(input);
        if (!ok)
            goto done;
    }
    if (archive_write_close(a) != ARCHIVE_OK || fsync(fd))
        goto done;
    r = 0;
done:
    if (a)
        archive_write_free(a);
    if (close(fd))
        r = -1;
    if (r) {
        unlink(path);
        return sb_fail(e, "archive_write", "Cannot commit stable archive");
    }
    json_object *verified = NULL;
    r = sb_archive_verify(path, &verified, e);
    if (verified)
        json_object_put(verified);
    if (r)
        unlink(path);
    return r;
}
static int validate_manifest(json_object *m, sb_error *e) {
    const char *rep = sb_str(m, "representation", "");
    json_object *files = sb_get(m, "files");
    if (sb_num(m, "schema", 0) != 1 || strcmp(sb_str(m, "application", ""), "PS5 SaveBackup") ||
        !sb_id(sb_str(m, "backup_id", "")) || !sb_id(sb_str(m, "device_id", "")) ||
        !sb_id(sb_str(m, "user_id", "")) || !sb_id(sb_str(m, "save_id", "")) ||
        strncmp(sb_str(m, "title_id", ""), "PPSA", 4) ||
        (strcmp(rep, "encrypted") && strcmp(rep, "decrypted")) || !files ||
        !json_object_is_type(files, json_type_array) || !json_object_array_length(files) ||
        json_object_array_length(files) > SB_MAX_FILES)
        return sb_fail(e, "manifest_invalid", "Unsupported or incomplete PS5 manifest");
    const char *title = sb_str(m, "title_id", "");
    if (strlen(title) != 9 || strspn(title + 4, "0123456789") != 5 || strlen(sb_str(m, "user_id", "")) > 64 ||
        strlen(sb_str(m, "save_id", "")) > 127)
        return sb_fail(e, "manifest_identity", "Invalid PS5 save identity");
    if (strlen(sb_str(m, "game_name", "")) > 256 || strlen(sb_str(m, "native_profile", "")) > 64 ||
        strlen(sb_str(m, "app_version", "")) > 64 || strlen(sb_str(m, "fingerprint", "")) != 64)
        return sb_fail(e, "manifest_limits", "Manifest metadata exceeds supported bounds");
    uint64_t total = 0;
    for (size_t i = 0; i < json_object_array_length(files); i++) {
        json_object *f = json_object_array_get_idx(files, i);
        const char *p = sb_str(f, "path", ""), *h = sb_str(f, "sha256", "");
        int64_t n = sb_num(f, "size", -1);
        if (!sb_relative(p) || strlen(h) != 64 || strspn(h, "0123456789abcdef") != 64 || n < 0 ||
            (uint64_t)n > SB_MAX_BYTES - total)
            return sb_fail(e, "manifest_file", "Invalid manifest file");
        total += (uint64_t)n;
        for (size_t k = 0; k < i; k++)
            if (!strcasecmp(p, sb_str(json_object_array_get_idx(files, k), "path", "")))
                return sb_fail(e, "archive_duplicate", "Duplicate or case collision");
    }
    return 0;
}
/* Verify every decompressed byte and every name before extraction. A second pass writes only
 * into an isolated staging directory; callers never point extraction at system saves. */
static int read_archive(const char *path, const char *extract, json_object **result, sb_error *e) {
    struct archive *a = archive_read_new();
    if (!a)
        return -1;
    archive_read_support_format_zip(a);
    archive_read_support_filter_none(a);
    int fd = open(path, O_RDONLY | O_NOFOLLOW), r = -1;
    struct stat st;
    json_object *m = NULL;
    unsigned char *seen = NULL;
    size_t count = 0;
    unsigned entries = 0;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 22 ||
        archive_read_open_fd(a, fd, SB_CHUNK) != ARCHIVE_OK)
        goto done;
    struct archive_entry *entry;
    int next;
    while ((next = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
        const char *name = archive_entry_pathname(entry);
        la_int64_t size = archive_entry_size(entry);
        if (++entries > SB_MAX_FILES + 1 || !name || !sb_relative(name) ||
            archive_entry_filetype(entry) != AE_IFREG || archive_entry_symlink(entry) ||
            archive_entry_hardlink(entry) || archive_entry_is_encrypted(entry) || size < 0)
            goto done;
        if (entries == 1) {
            if (strcmp(name, "manifest.json") || size < 2 || size > SB_MAX_JSON)
                goto done;
            char *buf = malloc((size_t)size + 1);
            if (!buf)
                goto done;
            size_t used = 0;
            la_ssize_t n;
            while (used < (size_t)size && (n = archive_read_data(a, buf + used, (size_t)size - used)) > 0)
                used += (size_t)n;
            m = used == (size_t)size ? sb_parse(buf, used, e) : NULL;
            free(buf);
            if (!m || validate_manifest(m, e))
                goto done;
            count = json_object_array_length(sb_get(m, "files"));
            seen = calloc(count, 1);
            if (!seen)
                goto done;
            continue;
        }
        if (strncmp(name, "data/", 5) || !m)
            goto done;
        size_t index = count;
        json_object *file = NULL;
        for (size_t i = 0; i < count; i++) {
            json_object *f = json_object_array_get_idx(sb_get(m, "files"), i);
            if (!strcmp(name + 5, sb_str(f, "path", ""))) {
                index = i;
                file = f;
                break;
            }
        }
        if (index == count || seen[index] || size != sb_num(file, "size", -1))
            goto done;
        seen[index] = 1;
        int out = -1;
        if (extract) {
            out = sb_open_beneath(extract, name + 5, O_WRONLY | O_CREAT | O_EXCL, 0600, true);
            if (out < 0)
                goto done;
        }
        EVP_MD_CTX *ctx = EVP_MD_CTX_new();
        if (!ctx) {
            if (out >= 0)
                close(out);
            goto done;
        }
        int ok = EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) == 1;
        unsigned char buf[SB_CHUNK], digest[32];
        uint64_t total = 0;
        la_ssize_t n = 0;
        while (ok && (n = archive_read_data(a, buf, sizeof(buf))) > 0) {
            total += (uint64_t)n;
            if (total > (uint64_t)size) {
                ok = 0;
                break;
            }
            ok = EVP_DigestUpdate(ctx, buf, (size_t)n) == 1;
            if (out >= 0) {
                size_t used = 0;
                while (used < (size_t)n) {
                    ssize_t w = write(out, buf + used, (size_t)n - used);
                    if (w <= 0) {
                        ok = 0;
                        break;
                    }
                    used += (size_t)w;
                }
            }
        }
        unsigned len = 0;
        ok = ok && n == 0 && total == (uint64_t)size && EVP_DigestFinal_ex(ctx, digest, &len) == 1 &&
             len == 32;
        EVP_MD_CTX_free(ctx);
        if (out >= 0) {
            if (fsync(out))
                ok = 0;
            if (close(out))
                ok = 0;
        }
        char hash[65];
        for (unsigned i = 0; i < 32; i++)
            snprintf(hash + i * 2, 3, "%02x", digest[i]);
        if (!ok || strcmp(hash, sb_str(file, "sha256", "")))
            goto done;
    }
    if (next != ARCHIVE_EOF || !m || entries != count + 1 || archive_read_close(a) != ARCHIVE_OK)
        goto done;
    for (size_t i = 0; i < count; i++)
        if (!seen[i])
            goto done;
    if (result) {
        *result = m;
        m = NULL;
    }
    r = 0;
done:
    if (fd >= 0)
        close(fd);
    archive_read_free(a);
    free(seen);
    if (m)
        json_object_put(m);
    if (r && (!e || !*e->code))
        sb_fail(e, "archive_invalid", "Archive structure, metadata, CRC or SHA-256 mismatch");
    return r;
}
int sb_archive_verify(const char *path, json_object **m, sb_error *e) {
    if (m)
        *m = NULL;
    return read_archive(path, NULL, m, e);
}
int sb_archive_extract(const char *path, const char *root, sb_error *e) {
    if (sb_archive_verify(path, NULL, e))
        return -1;
    return read_archive(path, root, NULL, e);
}
