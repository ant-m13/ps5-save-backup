#include "sb.h"
#include <curl/curl.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <time.h>
#include "assets.h"

typedef struct {
    char *data;
    size_t length;
    uint64_t content_length;
} response;
typedef struct {
    FILE *file;
    uint64_t size, limit;
} download;
static size_t memory_write(char *ptr, size_t size, size_t count, void *ctx) {
    response *b = ctx;
    if (size && count > SIZE_MAX / size)
        return 0;
    size_t n = size * count;
    if (n > SB_MAX_JSON - b->length)
        return 0;
    char *p = realloc(b->data, b->length + n + 1);
    if (!p)
        return 0;
    b->data = p;
    memcpy(p + b->length, ptr, n);
    b->length += n;
    p[b->length] = 0;
    return n;
}
static size_t file_write(char *ptr, size_t size, size_t count, void *ctx) {
    download *d = ctx;
    if (size && count > SIZE_MAX / size)
        return 0;
    size_t n = size * count;
    if (n > d->limit - d->size)
        return 0;
    size_t wrote = fwrite(ptr, 1, n, d->file);
    d->size += wrote;
    return wrote;
}
int sb_network_init(void) {
    return curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK ? 0 : -1;
}
static const char *api_base(void) {
#ifdef SB_TESTING
    const char *p = getenv("SB_TEST_YANDEX_BASE");
    if (p && !strncmp(p, "https://127.0.0.1:", 18))
        return p;
#endif
    return "https://cloud-api.yandex.net/v1/disk";
}
static bool yandex_url(const char *url, bool api) {
    CURLU *u = curl_url();
    char *scheme = NULL, *host = NULL, *user = NULL, *port = NULL;
    bool ok = false;
    if (u && curl_url_set(u, CURLUPART_URL, url, 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_HOST, &host, 0) == CURLUE_OK) {
        size_t n = strlen(host);
        ok = !strcmp(scheme, "https") && ((api && !strcmp(host, "cloud-api.yandex.net")) ||
                                          (!api && ((n > 11 && !strcmp(host + n - 11, ".yandex.net")) ||
                                                    (n > 10 && !strcmp(host + n - 10, ".yandex.ru")))));
        if (curl_url_get(u, CURLUPART_USER, &user, 0) == CURLUE_OK)
            ok = false;
        if (curl_url_get(u, CURLUPART_PORT, &port, 0) == CURLUE_OK && strcmp(port, "443"))
            ok = false;
#ifdef SB_TESTING
        const char *base = api_base();
        if (!strncmp(base, "https://127.0.0.1:", 18) && !strncmp(url, base, strlen(base)))
            ok = true;
#endif
    }
    curl_free(scheme);
    curl_free(host);
    curl_free(user);
    curl_free(port);
    curl_url_cleanup(u);
    return ok;
}
static char *encoded(CURL *c, const char *path, bool slashes) {
    char *out = malloc(strlen(path) * 3 + 1);
    if (!out)
        return NULL;
    out[0] = 0;
    if (!slashes) {
        char *p = curl_easy_escape(c, path, 0);
        if (p) {
            strcpy(out, p);
            curl_free(p);
        } else {
            free(out);
            return NULL;
        }
        return out;
    }
    const char *start = path;
    size_t used = 0;
    for (const char *p = path;; p++)
        if (*p == '/' || !*p) {
            char *part = curl_easy_escape(c, start, (int)(p - start));
            if (!part) {
                free(out);
                return NULL;
            }
            size_t n = strlen(part);
            memcpy(out + used, part, n);
            used += n;
            curl_free(part);
            if (!*p)
                break;
            out[used++] = '/';
            start = p + 1;
        }
    out[used] = 0;
    return out;
}
static int request(sb_store *s, const char *url, const char *method, struct curl_slist *headers,
                   const char *upload_file, const char *download_file, response *reply, long *status,
                   bool credentials, sb_error *e) {
    CURL *c = curl_easy_init();
    if (!c)
        return sb_fail(e, "network_memory", "Cannot allocate HTTP client");
    FILE *input = NULL, *output = NULL;
    download target = {0};
    target.limit = (uint64_t)sb_num(s->config, "_read_limit", (int64_t)SB_MAX_BYTES);
    struct stat st;
    int result = -1;
    struct curl_blob ca = {(void *)sb_ca, sb_ca_size, CURL_BLOB_COPY};
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 600L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 128L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 45L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    const char *custom = sb_str(s->config, "custom_ca", "");
    if (*custom)
        curl_easy_setopt(c, CURLOPT_CAINFO, custom);
    else
        curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &ca);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https,ftp,ftps");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "PS5-SaveBackup/" SB_VERSION);
    curl_easy_setopt(c, CURLOPT_FTP_SKIP_PASV_IP, 1L);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    if (!strcmp(sb_str(s->config, "type", ""), "ftps"))
        curl_easy_setopt(c, CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
    if (credentials && strcmp(sb_str(s->config, "type", ""), "yandex")) {
        curl_easy_setopt(c, CURLOPT_USERNAME, sb_str(s->config, "username", ""));
        curl_easy_setopt(c, CURLOPT_PASSWORD, sb_str(s->config, "password", ""));
        curl_easy_setopt(c, CURLOPT_HTTPAUTH, (long)CURLAUTH_ANY);
        const char *token = sb_str(s->config, "token", "");
        if (*token) {
            curl_easy_setopt(c, CURLOPT_XOAUTH2_BEARER, token);
            curl_easy_setopt(c, CURLOPT_HTTPAUTH, (long)CURLAUTH_BEARER);
        }
    }
    if (download_file) {
        int fd = open(download_file, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd < 0) {
            sb_fail(e, "write_failed", "Cannot create download staging file");
            goto done;
        }
        output = fdopen(fd, "wb");
        if (!output) {
            close(fd);
            goto done;
        }
        target.file = output;
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, file_write);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &target);
        curl_easy_setopt(c, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)SB_MAX_BYTES);
    } else {
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, memory_write);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, reply);
    }
    if (upload_file && credentials && !strcmp(sb_str(s->config, "type", ""), "webdav") &&
        !*sb_str(s->config, "token", "")) {
        /* Negotiate Basic/Digest with a bodyless request before sending an upload.
         * Otherwise a server may close on the first unauthenticated PUT while curl
         * is still writing its body, making a valid authentication challenge look
         * like CURLE_SEND_ERROR. Keep the same easy handle/origin for the upload. */
        curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
        CURLcode authentication = curl_easy_perform(c);
        long authentication_status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &authentication_status);
        curl_easy_setopt(c, CURLOPT_NOBODY, 0L);
        if (authentication != CURLE_OK || authentication_status == 401 || authentication_status == 403) {
            sb_fail(e,
                    authentication_status == 401 || authentication_status == 403 ? "credentials"
                                                                                 : "network_transfer",
                    "WebDAV authentication preflight failed");
            goto done;
        }
    }
    if (upload_file) {
        int fd = open(upload_file, O_RDONLY | O_NOFOLLOW);
        if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) {
            if (fd >= 0)
                close(fd);
            goto done;
        }
        input = fdopen(fd, "rb");
        if (!input) {
            close(fd);
            goto done;
        }
        curl_easy_setopt(c, CURLOPT_UPLOAD, 1L);
        curl_easy_setopt(c, CURLOPT_READDATA, input);
        curl_easy_setopt(c, CURLOPT_INFILESIZE_LARGE, (curl_off_t)st.st_size);
        curl_easy_setopt(c, CURLOPT_FTP_CREATE_MISSING_DIRS, (long)CURLFTP_CREATE_DIR_RETRY);
    }
    if (!strcmp(method, "HEAD"))
        curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    else if (strcmp(method, "GET") && strcmp(method, "PUT"))
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    if (!strcmp(method, "PUT") && !upload_file) {
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, "");
    }
    CURLcode code = curl_easy_perform(c);
    long status_code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status_code);
    if (status)
        *status = status_code;
    if (code != CURLE_OK) {
#ifdef SB_TESTING
        fprintf(stderr, "Synthetic transport diagnostic: method=%s curl=%d status=%ld\n", method, (int)code,
                status_code);
#endif
        sb_fail(e,
                code == CURLE_REMOTE_FILE_NOT_FOUND      ? "not_found"
                : code == CURLE_LOGIN_DENIED             ? "credentials"
                : code == CURLE_PEER_FAILED_VERIFICATION ? "tls_validation"
                : code == CURLE_OPERATION_TIMEDOUT       ? "network_timeout"
                                                         : "network_transfer",
                "Transport failed; credentials and URLs omitted");
        goto done;
    }
    if (status_code < 200 || status_code >= 300) {
        sb_fail(e,
                status_code == 404 || status_code == 550                         ? "not_found"
                : status_code == 401 || status_code == 403 || status_code == 530 ? "credentials"
                : status_code == 429                                             ? "rate_limited"
                : status_code == 409 || status_code == 412                       ? "already_exists"
                                                                                 : "remote_status",
                "Remote server rejected operation");
        goto done;
    }
    curl_off_t content = -1;
    curl_easy_getinfo(c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &content);
    if (reply)
        reply->content_length = content >= 0 ? (uint64_t)content : UINT64_MAX;
    if (input && ferror(input))
        goto done;
    if (output && (fflush(output) || fsync(fileno(output))))
        goto done;
    result = 0;
done:
    if (input)
        fclose(input);
    if (output && fclose(output))
        result = -1;
    if (result && download_file)
        unlink(download_file);
    curl_easy_cleanup(c);
    if (result && !*e->code)
        sb_fail(e, "network_transfer", "Incomplete network operation");
    return result;
}
static int plain_url(sb_store *s, const char *key, char out[8192]) {
    CURL *c = curl_easy_init();
    if (!c)
        return -1;
    char *p = encoded(c, key, true);
    curl_easy_cleanup(c);
    if (!p)
        return -1;
    const char *base = sb_str(s->config, "url", "");
    int n = snprintf(out, 8192, "%s%s%s", base, base[strlen(base) - 1] == '/' ? "" : "/", p);
    free(p);
    return n < 0 || n >= 8192 ? -1 : 0;
}
static json_object *yd_request(sb_store *s, const char *method, const char *route, const char *key,
                               const char *extra, sb_error *e) {
    CURL *c = curl_easy_init();
    if (!c)
        return NULL;
    char path[SB_PATH];
    if (sb_path(path, sizeof(path), sb_str(s->config, "folder", "PS5SaveBackup"), key)) {
        curl_easy_cleanup(c);
        return NULL;
    }
    char *enc = encoded(c, path, false);
    curl_easy_cleanup(c);
    if (!enc)
        return NULL;
    char url[8192];
    int n =
        snprintf(url, sizeof(url), "%s/resources%s?path=%s%s", api_base(), route, enc, extra ? extra : "");
    free(enc);
    if (n < 0 || n >= (int)sizeof(url))
        return NULL;
    char auth[4200];
    snprintf(auth, sizeof(auth), "Authorization: OAuth %s", sb_str(s->config, "token", ""));
    struct curl_slist *h = curl_slist_append(NULL, auth);
    response b = {0};
    long status = 0;
    int r = request(s, url, method, h, NULL, NULL, &b, &status, true, e);
    curl_slist_free_all(h);
    json_object *j = NULL;
    if (!r) {
        if (b.length)
            j = sb_parse(b.data, b.length, e);
        else
            j = json_object_new_object();
    }
    free(b.data);
    return j;
}
static int yd_wait(sb_store *s, json_object *j, sb_error *e) {
    const char *link = sb_str(j, "href", "");
    if (!*link)
        return 0;
    if (!yandex_url(link, true))
        return sb_fail(e, "redirect_origin", "Untrusted Yandex operation URL");
    char url[8192];
    if (strlen(link) >= sizeof(url))
        return -1;
    strcpy(url, link);
    char auth[4200];
    snprintf(auth, sizeof(auth), "Authorization: OAuth %s", sb_str(s->config, "token", ""));
    struct curl_slist *h = curl_slist_append(NULL, auth);
    int r = -1;
    for (unsigned i = 0; i < 30; i++) {
        response b = {0};
        long status = 0;
        if (request(s, url, "GET", h, NULL, NULL, &b, &status, true, e)) {
            free(b.data);
            break;
        }
        json_object *v = sb_parse(b.data, b.length, e);
        free(b.data);
        if (!v)
            break;
        const char *state = sb_str(v, "status", "");
        if (!strcmp(state, "success")) {
            r = 0;
            json_object_put(v);
            break;
        }
        bool pending = !strcmp(state, "in-progress");
        json_object_put(v);
        if (!pending)
            break;
        struct timespec delay = {0, 200000000};
        nanosleep(&delay, NULL);
    }
    curl_slist_free_all(h);
    return r ? sb_fail(e, "yandex_async", "Asynchronous operation not confirmed") : 0;
}
static int yd_mkdir_one(sb_store *s, const char *key, sb_error *e) {
    json_object *j = yd_request(s, "PUT", "", key, NULL, e);
    if (j) {
        json_object_put(j);
        return 0;
    }
    if (strcmp(e->code, "already_exists"))
        return -1;
    /* 409 may mean a missing parent, not an existing directory. Confirm type. */
    memset(e, 0, sizeof(*e));
    j = yd_request(s, "GET", "", key, "&fields=type", e);
    bool directory = j && !strcmp(sb_str(j, "type", ""), "dir");
    if (j)
        json_object_put(j);
    return directory ? 0
                     : sb_fail(e, "yandex_directory", "Destination parent is not an accessible directory");
}
static int yd_mkdir_tree(sb_store *s, const char *key, sb_error *e) {
    char copy[SB_PATH];
    snprintf(copy, sizeof(copy), "%s", key);
    for (char *p = copy;; p++) {
        if (*p != '/' && *p)
            continue;
        char saved = *p;
        *p = 0;
        int r = yd_mkdir_one(s, copy, e);
        *p = saved;
        if (r)
            return r;
        if (!saved)
            return 0;
    }
}
static int yandex_op(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size,
                     sb_error *e) {
    json_object *j = NULL;
    int r = -1;
    if (!strcmp(op, "stat")) {
        j = yd_request(s, "GET", "", key, "&fields=size,type", e);
        if (j && strcmp(sb_str(j, "type", ""), "file") == 0 && sb_num(j, "size", -1) >= 0) {
            if (size)
                *size = (uint64_t)sb_num(j, "size", 0);
            r = 0;
        }
    } else if (!strcmp(op, "mkdir")) {
        /* First create the configured root from the disk root, then managed keys. */
        json_object *root_config = NULL;
        if (json_object_deep_copy(s->config, &root_config, NULL))
            return -1;
        sb_setstr(root_config, "folder", "");
        sb_store disk_root = {root_config, NULL};
        r = yd_mkdir_tree(&disk_root, sb_str(s->config, "folder", "PS5SaveBackup"), e);
        json_object_put(root_config);
        if (!r)
            r = yd_mkdir_tree(s, key, e);
    } else if (!strcmp(op, "publish")) {
        CURL *c = curl_easy_init();
        if (!c)
            return -1;
        char from[SB_PATH];
        sb_path(from, sizeof(from), sb_str(s->config, "folder", "PS5SaveBackup"), key);
        char *enc = encoded(c, from, false);
        curl_easy_cleanup(c);
        if (!enc)
            return -1;
        char extra[8192];
        snprintf(extra, sizeof(extra), "&from=%s&overwrite=false", enc);
        free(enc);
        j = yd_request(s, "POST", "/move", file, extra, e);
        if (j)
            r = yd_wait(s, j, e);
    } else if (!strcmp(op, "remove")) {
        j = yd_request(s, "DELETE", "", key, "&permanently=true", e);
        if (j)
            r = yd_wait(s, j, e);
    } else if (!strcmp(op, "put") || !strcmp(op, "get")) {
        bool put = !strcmp(op, "put");
        j = yd_request(s, "GET", put ? "/upload" : "/download", key, put ? "&overwrite=false" : NULL, e);
        if (j) {
            const char *url = sb_str(j, "href", "");
            if (!yandex_url(url, false)) {
                sb_fail(e, "redirect_origin", "Untrusted temporary transfer URL");
            } else {
                response b = {0};
                long status = 0;
                r = request(s, url, put ? "PUT" : "GET", NULL, put ? file : NULL, put ? NULL : file, &b,
                            &status, false, e);
                free(b.data);
            }
        }
    } else
        sb_fail(e, "unsupported", "Unsupported Yandex operation");
    if (j)
        json_object_put(j);
    if (r && !*e->code)
        sb_fail(e, "yandex_response", "Invalid Yandex response");
    return r;
}
static int ftp_quote(sb_store *s, const char *first, const char *second, sb_error *e) {
    CURL *c = curl_easy_init();
    if (!c)
        return -1;
    struct curl_slist *q = NULL;
    q = curl_slist_append(q, first);
    if (second)
        q = curl_slist_append(q, second);
    response b = {0};
    curl_easy_setopt(c, CURLOPT_URL, sb_str(s->config, "url", ""));
    curl_easy_setopt(c, CURLOPT_USERNAME, sb_str(s->config, "username", ""));
    curl_easy_setopt(c, CURLOPT_PASSWORD, sb_str(s->config, "password", ""));
    curl_easy_setopt(c, CURLOPT_QUOTE, q);
    curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "ftp,ftps");
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    struct curl_blob ca = {(void *)sb_ca, sb_ca_size, CURL_BLOB_COPY};
    curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &ca);
    if (*sb_str(s->config, "custom_ca", "")) {
        curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, NULL);
        curl_easy_setopt(c, CURLOPT_CAINFO, sb_str(s->config, "custom_ca", ""));
    }
    if (!strcmp(sb_str(s->config, "type", ""), "ftps"))
        curl_easy_setopt(c, CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, memory_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    CURLcode code = curl_easy_perform(c);
    free(b.data);
    curl_slist_free_all(q);
    curl_easy_cleanup(c);
    return code == CURLE_OK ? 0 : sb_fail(e, "ftp_command", "FTP command failed");
}
static int ftp_path(sb_store *s, const char *key, char out[SB_PATH]) {
    CURLU *u = curl_url();
    char *p = NULL;
    int r = -1;
    if (curl_url_set(u, CURLUPART_URL, sb_str(s->config, "url", ""), 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_PATH, &p, CURLU_URLDECODE) == CURLUE_OK && !strpbrk(p, "\r\n"))
        r = sb_path(out, SB_PATH, p, key);
    curl_free(p);
    curl_url_cleanup(u);
    return r;
}
int sb_net_op(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size, sb_error *e) {
    const char *type = sb_str(s->config, "type", "");
    if (!strcmp(type, "yandex"))
        return yandex_op(s, op, key, file, size, e);
    bool ftp = !strcmp(type, "ftp") || !strcmp(type, "ftps");
    char url[8192];
    if (plain_url(s, key, url))
        return sb_fail(e, "url_limit", "Storage URL too long");
    if (ftp && (!strcmp(op, "mkdir") || !strcmp(op, "publish") || !strcmp(op, "remove"))) {
        char path[SB_PATH], command[SB_PATH + 16], second[SB_PATH + 16];
        if (ftp_path(s, key, path))
            return -1;
        if (!strcmp(op, "mkdir")) {
            /* Upload creates intermediate folders. MKD allows existing directories via leading '*'. */
            for (char *p = path + 1;; p++)
                if (*p == '/' || !*p) {
                    char c = *p;
                    *p = 0;
                    snprintf(command, sizeof(command), "*MKD %s", path);
                    int r = ftp_quote(s, command, NULL, e);
                    *p = c;
                    if (r)
                        return r;
                    if (!c)
                        break;
                }
            return 0;
        }
        snprintf(command, sizeof(command), "%s %s", !strcmp(op, "publish") ? "RNFR" : "DELE", path);
        if (!strcmp(op, "publish")) {
            char to[SB_PATH];
            if (ftp_path(s, file, to))
                return -1;
            uint64_t unused;
            sb_error check = {0};
            if (!sb_net_op(s, "stat", file, NULL, &unused, &check))
                return sb_fail(e, "already_exists", "FTP target already exists");
            if (strcmp(check.code, "not_found"))
                return sb_fail(e, "ftp_stat", "Cannot exclude existing FTP publication");
            snprintf(second, sizeof(second), "RNTO %s", to);
            return ftp_quote(s, command, second, e);
        }
        return ftp_quote(s, command, NULL, e);
    }
    struct curl_slist *h = NULL;
    response b = {0};
    long status = 0;
    int r = -1;
    const char *method = !strcmp(op, "stat")      ? "HEAD"
                         : !strcmp(op, "put")     ? "PUT"
                         : !strcmp(op, "get")     ? "GET"
                         : !strcmp(op, "mkdir")   ? "MKCOL"
                         : !strcmp(op, "publish") ? "MOVE"
                         : !strcmp(op, "remove")  ? "DELETE"
                                                  : NULL;
    if (!method)
        return sb_fail(e, "unsupported", "Unsupported network operation");
    if (!strcmp(op, "mkdir") && !ftp) {
        char keycopy[SB_PATH];
        snprintf(keycopy, sizeof(keycopy), "%s", key);
        for (char *p = keycopy;; p++)
            if (*p == '/' || !*p) {
                char c = *p;
                *p = 0;
                char folder[8192];
                if (plain_url(s, keycopy, folder))
                    return -1;
                response part = {0};
                long code = 0;
                int result = request(s, folder, "MKCOL", NULL, NULL, NULL, &part, &code, true, e);
                free(part.data);
                *p = c;
                if (result && code != 405)
                    return -1;
                if (!c)
                    break;
            }
        return 0;
    }
    if (!strcmp(op, "put"))
        h = curl_slist_append(h, "If-None-Match: *");
    if (!strcmp(op, "publish")) {
        char dest[8192], header[8220];
        if (plain_url(s, file, dest))
            return -1;
        snprintf(header, sizeof(header), "Destination: %s", dest);
        h = curl_slist_append(h, header);
        h = curl_slist_append(h, "Overwrite: F");
    }
    r = request(s, url, method, h, !strcmp(op, "put") ? file : NULL, !strcmp(op, "get") ? file : NULL, &b,
                &status, true, e);
    /* HEAD body is deliberately not treated as a size. Stat consumers need exact metadata. */
    if (!r && !strcmp(op, "stat") && size)
        *size = b.content_length;
    free(b.data);
    curl_slist_free_all(h);
    return r;
}
static void list_add(json_object *arr, const char *name, bool dir, int64_t size) {
    if (!sb_relative(name) || strchr(name, '/'))
        return;
    json_object *j = json_object_new_object();
    sb_setstr(j, "name", name);
    sb_setbool(j, "directory", dir);
    sb_setnum(j, "size", size);
    json_object_array_add(arr, j);
}
static void dav_nodes(xmlNode *node, json_object *arr, const char *root, unsigned *skip) {
    for (xmlNode *n = node; n; n = n->next) {
        if (n->type == XML_ELEMENT_NODE && !xmlStrcmp(n->name, (xmlChar *)"response")) {
            xmlNode *href = NULL;
            bool dir = false;
            xmlNode *stack[128];
            unsigned used = 0;
            stack[used++] = n->children;
            while (used) {
                xmlNode *x = stack[--used];
                for (; x; x = x->next) {
                    if (!xmlStrcmp(x->name, (xmlChar *)"href"))
                        href = x;
                    if (!xmlStrcmp(x->name, (xmlChar *)"collection"))
                        dir = true;
                    if (x->children && used < 128)
                        stack[used++] = x->children;
                }
            }
            if (href) {
                xmlChar *value = xmlNodeGetContent(href);
                char *decoded = NULL;
                CURL *c = curl_easy_init();
                if (c && value)
                    decoded = curl_easy_unescape(c, (const char *)value, 0, NULL);
                if (decoded) {
                    size_t len = strlen(decoded);
                    if (len && decoded[len - 1] == '/')
                        decoded[--len] = 0;
                    size_t base = strlen(root);
                    if (!strncmp(decoded, root, base) && decoded[base] == '/' && decoded[base + 1]) {
                        if (*skip)
                            (*skip)--;
                        else if (json_object_array_length(arr) < 128)
                            list_add(arr, decoded + base + 1, dir, 0);
                    }
                    curl_free(decoded);
                }
                if (c)
                    curl_easy_cleanup(c);
                xmlFree(value);
            }
        } else if (n->children)
            dav_nodes(n->children, arr, root, skip);
    }
}
json_object *sb_net_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e) {
    const char *type = sb_str(s->config, "type", "");
    json_object *out = json_object_new_array();
    if (!strcmp(type, "yandex")) {
        char extra[128];
        snprintf(extra, sizeof(extra), "&limit=128&offset=%u", offset);
        json_object *j = yd_request(s, "GET", "", prefix, extra, e);
        if (!j) {
            json_object_put(out);
            return NULL;
        }
        json_object *items = sb_get(sb_get(j, "_embedded"), "items");
        if (!items || !json_object_is_type(items, json_type_array)) {
            json_object_put(j);
            json_object_put(out);
            sb_fail(e, "yandex_list", "Invalid directory response");
            return NULL;
        }
        for (size_t i = 0; i < json_object_array_length(items); i++) {
            json_object *v = json_object_array_get_idx(items, i);
            list_add(out, sb_str(v, "name", ""), !strcmp(sb_str(v, "type", ""), "dir"), sb_num(v, "size", 0));
        }
        json_object_put(j);
        return out;
    }
    char url[8192];
    if (plain_url(s, prefix, url)) {
        json_object_put(out);
        return NULL;
    }
    response b = {0};
    long status = 0;
    bool ftp = !strcmp(type, "ftp") || !strcmp(type, "ftps");
    struct curl_slist *h = NULL;
    if (ftp) {
        size_t n = strlen(url);
        if (n + 1 < sizeof(url)) {
            url[n] = '/';
            url[n + 1] = 0;
        }
    } else
        h = curl_slist_append(h, "Depth: 1");
    int r = request(s, url, ftp ? "MLSD" : "PROPFIND", h, NULL, NULL, &b, &status, true, e);
    curl_slist_free_all(h);
    if (r) {
        free(b.data);
        json_object_put(out);
        return NULL;
    }
    if (ftp) {
        char *save = NULL;
        for (char *line = strtok_r(b.data, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
            char *space = strchr(line, ' ');
            if (!space)
                continue;
            *space++ = 0;
            bool dir = strstr(line, "type=dir;") != NULL;
            bool file = strstr(line, "type=file;") != NULL;
            if (!dir && !file)
                continue;
            if (offset) {
                offset--;
                continue;
            }
            if (json_object_array_length(out) == 128)
                break;
            list_add(out, space, dir, 0);
        }
    } else {
        if (!b.data || strstr(b.data, "<!DOCTYPE") || strstr(b.data, "<!ENTITY")) {
            r = -1;
        } else {
            xmlDoc *doc = xmlReadMemory(b.data, (int)b.length, "listing.xml", NULL,
                                        XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
            CURLU *u = curl_url();
            char *root = NULL;
            if (doc && curl_url_set(u, CURLUPART_URL, url, 0) == CURLUE_OK &&
                curl_url_get(u, CURLUPART_PATH, &root, CURLU_URLDECODE) == CURLUE_OK) {
                size_t n = strlen(root);
                if (n && root[n - 1] == '/')
                    root[n - 1] = 0;
                dav_nodes(xmlDocGetRootElement(doc), out, root, &offset);
            } else
                r = -1;
            curl_free(root);
            curl_url_cleanup(u);
            if (doc)
                xmlFreeDoc(doc);
        }
    }
    free(b.data);
    if (r) {
        json_object_put(out);
        sb_fail(e, "xml_invalid", "Unsafe or invalid DAV listing");
        return NULL;
    }
    return out;
}
