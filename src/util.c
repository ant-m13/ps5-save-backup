#include "sb.h"
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <float.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

int sb_fail(sb_error *e, const char *code, const char *detail) {
    if (e) {
        snprintf(e->code, sizeof(e->code), "%s", code);
        snprintf(e->detail, sizeof(e->detail), "%s", detail);
    }
    return -1;
}
int sb_path(char *out, size_t cap, const char *a, const char *b) {
    int n = snprintf(out, cap, "%s%s%s", a, *a && a[strlen(a) - 1] != '/' ? "/" : "", b);
    return n < 0 || (size_t)n >= cap ? -1 : 0;
}
bool sb_id(const char *s) {
    if (!s || !*s || strlen(s) > 128)
        return false;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '-' && *s != '_')
            return false;
    return true;
}
bool sb_relative(const char *p) {
    if (!p || !*p || *p == '/' || strlen(p) >= 1024)
        return false;
    const char *part = p;
    for (const unsigned char *s = (const unsigned char *)p;; s++) {
        if (*s && (*s < 32 || *s == 127 || *s == '\\' || *s == ':' || *s == '%' || *s == '?' || *s == '#' ||
                   *s == '*'))
            return false;
        if (!*s || *s == '/') {
            size_t n = (size_t)((const char *)s - part);
            if (!n || n > 255 || (n == 1 && part[0] == '.') || (n == 2 && !memcmp(part, "..", 2)) ||
                part[n - 1] == '.' || part[n - 1] == ' ')
                return false;
            if (!*s)
                break;
            part = (const char *)s + 1;
        }
    }
    return true;
}
int sb_mkdirs(const char *path, unsigned mode) {
    char p[SB_PATH];
    if (!path || *path != '/' || strlen(path) >= sizeof(p))
        return -1;
    snprintf(p, sizeof(p), "%s", path);
    int fd = open("/", O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return -1;
    char *save = NULL;
    for (char *s = strtok_r(p, "/", &save); s; s = strtok_r(NULL, "/", &save)) {
        if (!strcmp(s, ".") || !strcmp(s, "..") || (mkdirat(fd, s, mode) && errno != EEXIST)) {
            close(fd);
            return -1;
        }
        int next = openat(fd, s, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        close(fd);
        fd = next;
        if (fd < 0)
            return -1;
    }
    return close(fd);
}
int sb_open_beneath(const char *root, const char *relative, int flags, unsigned mode, bool parents) {
    if (!sb_relative(relative)) {
        errno = EINVAL;
        return -1;
    }
    /* Reopen every absolute component with O_NOFOLLOW, including configured roots. */
    char absolute[SB_PATH], copy[SB_PATH];
    if (*root != '/' || sb_path(absolute, sizeof(absolute), root, relative))
        return -1;
    snprintf(copy, sizeof(copy), "%s", absolute);
    int fd = open("/", O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return -1;
    char *save = NULL, *part = strtok_r(copy, "/", &save);
    while (part) {
        char *nextpart = strtok_r(NULL, "/", &save);
        if (!strcmp(part, ".") || !strcmp(part, "..")) {
            close(fd);
            return -1;
        }
        if (!nextpart) {
            int out = openat(fd, part, flags | O_NOFOLLOW | O_CLOEXEC, mode);
            close(fd);
            return out;
        }
        if (parents && mkdirat(fd, part, 0700) && errno != EEXIST) {
            close(fd);
            return -1;
        }
        int next = openat(fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        fd = next;
        if (fd < 0)
            return -1;
        part = nextpart;
    }
    close(fd);
    return -1;
}
int sb_sync_parent(const char *path) {
    char p[SB_PATH];
    snprintf(p, sizeof(p), "%s", path);
    char *slash = strrchr(p, '/');
    if (!slash)
        return -1;
    *slash = 0;
    int fd = open(*p ? p : "/", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    int r = fsync(fd);
    close(fd);
    return r;
}
json_object *sb_get(json_object *j, const char *key) {
    json_object *v = NULL;
    if (j)
        json_object_object_get_ex(j, key, &v);
    return v;
}
const char *sb_str(json_object *j, const char *k, const char *f) {
    json_object *v = sb_get(j, k);
    return v && json_object_is_type(v, json_type_string) ? json_object_get_string(v) : f;
}
int64_t sb_num(json_object *j, const char *k, int64_t f) {
    json_object *v = sb_get(j, k);
    return v && json_object_is_type(v, json_type_int) ? json_object_get_int64(v) : f;
}
bool sb_bool(json_object *j, const char *k, bool f) {
    json_object *v = sb_get(j, k);
    return v && json_object_is_type(v, json_type_boolean) ? json_object_get_boolean(v) : f;
}
void sb_setstr(json_object *j, const char *k, const char *v) {
    json_object_object_add(j, k, json_object_new_string(v));
}
void sb_setnum(json_object *j, const char *k, int64_t v) {
    json_object_object_add(j, k, json_object_new_int64(v));
}
void sb_setbool(json_object *j, const char *k, bool v) {
    json_object_object_add(j, k, json_object_new_boolean(v));
}
static bool json_safe(json_object *j, unsigned depth, size_t *keys, size_t *nodes) {
    if (depth > 24 || ++*nodes > 32768)
        return false;
    if (json_object_is_type(j, json_type_string))
        return strlen(json_object_get_string(j)) == (size_t)json_object_get_string_len(j);
    if (json_object_is_type(j, json_type_double)) {
        double value = json_object_get_double(j);
        return value >= -DBL_MAX && value <= DBL_MAX;
    }
    if (json_object_is_type(j, json_type_array)) {
        for (size_t i = 0; i < json_object_array_length(j); i++)
            if (!json_safe(json_object_array_get_idx(j, i), depth + 1, keys, nodes))
                return false;
    }
    if (json_object_is_type(j, json_type_object)) {
        json_object_object_foreach(j, k, v) {
            (void)k;
            (*keys)++;
            if (!json_safe(v, depth + 1, keys, nodes))
                return false;
        }
    }
    return true;
}
static char *json_ascii(const char *s, size_t n, size_t *length) {
    /* json-c 0.18 has a documented signed-char bug in STRICT + UTF8. Normalize
     * valid non-ASCII string codepoints to JSON escapes before strict parsing.
     * Syntax is retained, including invalid commas/comments, for the strict parser. */
    char *out = malloc(n * 6 + 1);
    if (!out)
        return NULL;
    size_t used = 0;
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 128) {
            if (quoted) {
                if (escaped) {
                    if (c == 'u' && i + 4 < n && !memcmp(s + i + 1, "0000", 4)) {
                        free(out);
                        return NULL;
                    }
                    escaped = false;
                } else if (c == '\\')
                    escaped = true;
                else if (c == '"')
                    quoted = false;
            } else if (c == '"')
                quoted = true;
            out[used++] = (char)c;
            continue;
        }
        if (!quoted || escaped) {
            free(out);
            return NULL;
        }
        unsigned count = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 ? 2 : 0;
        uint32_t cp = c & (count == 4 ? 7u : count == 3 ? 15u : 31u);
        if (!count || c > 0xf4 || i + count > n) {
            free(out);
            return NULL;
        }
        for (unsigned k = 1; k < count; k++) {
            unsigned char next = (unsigned char)s[i + k];
            if ((next & 0xc0) != 0x80) {
                free(out);
                return NULL;
            }
            cp = (cp << 6) | (next & 63u);
        }
        if ((count == 2 && cp < 0x80) || (count == 3 && cp < 0x800) || (count == 4 && cp < 0x10000) ||
            cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
            free(out);
            return NULL;
        }
        if (cp <= 0xffff)
            used += (size_t)sprintf(out + used, "\\u%04x", cp);
        else {
            cp -= 0x10000;
            used += (size_t)sprintf(out + used, "\\u%04x\\u%04x", 0xd800 + (cp >> 10), 0xdc00 + (cp & 1023));
        }
        i += count - 1;
    }
    out[used] = 0;
    *length = used;
    return out;
}
json_object *sb_parse(const char *s, size_t n, sb_error *e) {
    if (!s || n > SB_MAX_JSON || memchr(s, 0, n)) {
        sb_fail(e, "json_limit", "Invalid JSON size or NUL");
        return NULL;
    }
    size_t normalized_len = 0;
    char *normalized = json_ascii(s, n, &normalized_len);
    if (!normalized) {
        sb_fail(e, "json_invalid", "Invalid UTF8 or NUL escape");
        return NULL;
    }
    json_tokener *t = json_tokener_new_ex(24);
    if (!t) {
        free(normalized);
        return NULL;
    }
    json_tokener_set_flags(t, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    json_object *j = json_tokener_parse_ex(t, normalized, (int)normalized_len);
    size_t end = json_tokener_get_parse_end(t);
    while (end < normalized_len && isspace((unsigned char)normalized[end]))
        end++;
    size_t lexical_keys = 0, parsed_keys = 0, nodes = 0;
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < n; i++) {
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (s[i] == '\\')
                escaped = true;
            else if (s[i] == '"')
                quoted = false;
        } else if (s[i] == '"')
            quoted = true;
        else if (s[i] == ':')
            lexical_keys++;
    }
    if (json_tokener_get_error(t) != json_tokener_success || end != normalized_len || !j ||
        !json_safe(j, 0, &parsed_keys, &nodes) || lexical_keys != parsed_keys) {
#ifdef SB_TESTING
        fprintf(stderr, "Synthetic JSON parse diagnostic: error=%s end=%zu length=%zu keys=%zu/%zu\n",
                json_tokener_error_desc(json_tokener_get_error(t)), end, n, lexical_keys, parsed_keys);
#endif
        if (j)
            json_object_put(j);
        j = NULL;
        sb_fail(e, "json_invalid", "Malformed JSON");
    }
    json_tokener_free(t);
    free(normalized);
    return j;
}
json_object *sb_read_json(const char *path, sb_error *e) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (fd < 0) {
        sb_fail(e, "read_failed", "Cannot open JSON file");
        return NULL;
    }
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 2 || st.st_size > SB_MAX_JSON) {
        close(fd);
        sb_fail(e, "json_limit", "Invalid JSON file");
        return NULL;
    }
    size_t n = (size_t)st.st_size, used = 0;
    char *s = malloc(n + 1);
    if (!s) {
        close(fd);
        return NULL;
    }
    while (used < n) {
        ssize_t r = read(fd, s + used, n - used);
        if (r <= 0)
            break;
        used += (size_t)r;
    }
    close(fd);
    s[used] = 0;
    json_object *j = used == n ? sb_parse(s, n, e) : NULL;
    free(s);
    return j;
}
int sb_atomic_json(const char *path, json_object *j, sb_error *e) {
    char tmp[SB_PATH], random[33];
    if (sb_random(random, 16) || snprintf(tmp, sizeof(tmp), "%s.%s.tmp", path, random) >= (int)sizeof(tmp))
        return sb_fail(e, "path_limit", "Path too long");
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return sb_fail(e, "write_failed", "Cannot create temporary JSON");
    const char *s = json_object_to_json_string_ext(j, JSON_C_TO_STRING_PRETTY);
    size_t n = strlen(s), used = 0;
    while (used < n) {
        ssize_t r = write(fd, s + used, n - used);
        if (r <= 0)
            break;
        used += (size_t)r;
    }
    int r = used == n ? fsync(fd) : -1;
    if (close(fd))
        r = -1;
    if (!r)
        r = rename(tmp, path);
    if (!r)
        r = sb_sync_parent(path);
    if (r) {
        unlink(tmp);
        return sb_fail(e, "write_failed", "Cannot commit JSON");
    }
    return 0;
}
int sb_random(char *hex, size_t bytes) {
    unsigned char b[64];
    if (bytes > sizeof(b) || RAND_bytes(b, (int)bytes) != 1)
        return -1;
    for (size_t i = 0; i < bytes; i++)
        snprintf(hex + i * 2, 3, "%02x", b[i]);
    return 0;
}
static void hex_digest(const unsigned char *b, char out[65]) {
    for (size_t i = 0; i < 32; i++)
        snprintf(out + i * 2, 3, "%02x", b[i]);
}
int sb_hash(const void *data, size_t len, char out[65]) {
    unsigned char b[32];
    unsigned n = 0;
    if (EVP_Digest(data, len, b, &n, EVP_sha256(), NULL) != 1 || n != 32)
        return -1;
    hex_digest(b, out);
    return 0;
}
int sb_hash_fd(int fd, char out[65], uint64_t *size, sb_error *e) {
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx)
        return sb_fail(e, "memory", "Hash allocation");
    int ok = EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) == 1;
    unsigned char b[SB_CHUNK], digest[32];
    uint64_t total = 0;
    ssize_t n = 0;
    while (ok && (n = read(fd, b, sizeof(b))) > 0) {
        total += (uint64_t)n;
        if (total > SB_MAX_BYTES) {
            ok = 0;
            break;
        }
        ok = EVP_DigestUpdate(ctx, b, (size_t)n) == 1;
    }
    unsigned len = 0;
    ok = ok && n == 0 && EVP_DigestFinal_ex(ctx, digest, &len) == 1 && len == 32;
    EVP_MD_CTX_free(ctx);
    if (!ok)
        return sb_fail(e, "hash_failed", "Cannot hash complete file");
    hex_digest(digest, out);
    if (size)
        *size = total;
    return 0;
}
int sb_hash_file(const char *path, char out[65], uint64_t *size, sb_error *e) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (fd < 0)
        return sb_fail(e, "read_failed", "Cannot open file");
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(fd);
        return sb_fail(e, "unsafe_file", "Not an independent regular file");
    }
    int r = sb_hash_fd(fd, out, size, e);
    close(fd);
    return r;
}
uint64_t sb_mono(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
int sb_copy(const char *src, const char *dst, bool exclusive, sb_error *e) {
    int in = open(src, O_RDONLY | O_NOFOLLOW);
    if (in < 0)
        return sb_fail(e, "read_failed", "Cannot open source");
    struct stat st;
    if (fstat(in, &st) || !S_ISREG(st.st_mode)) {
        close(in);
        return sb_fail(e, "unsafe_file", "Not regular");
    }
    int out = open(dst, O_WRONLY | O_CREAT | O_NOFOLLOW | (exclusive ? O_EXCL : O_TRUNC), 0600);
    if (out < 0) {
        close(in);
        return sb_fail(e, "write_failed", "Cannot create output");
    }
    char buf[SB_CHUNK];
    ssize_t n;
    int r = 0;
    while ((n = read(in, buf, sizeof(buf))) > 0) {
        size_t used = 0;
        while (used < (size_t)n) {
            ssize_t w = write(out, buf + used, (size_t)n - used);
            if (w <= 0) {
                r = -1;
                break;
            }
            used += (size_t)w;
        }
        if (r)
            break;
    }
    if (n < 0 || fsync(out))
        r = -1;
    if (close(out))
        r = -1;
    close(in);
    if (r) {
        unlink(dst);
        return sb_fail(e, "copy_failed", "Incomplete copy");
    }
    return 0;
}
void sb_log(const char *event, const char *id, const sb_error *e) {
    /* Deliberately only fixed event/error codes and generated IDs: never URLs, bodies or credentials. */
    fprintf(stderr, "%lld %s id=%s code=%s\n", (long long)time(NULL), event, id && sb_id(id) ? id : "-",
            e ? e->code : "ok");
}
