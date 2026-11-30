#include "sb.h"
#include "assets.h"
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdio.h>
#include <openssl/crypto.h>

extern bool sb_interrupted(void);
typedef struct {
    char method[12], path[256], host[128], origin[256], cookie[256], csrf[80], pairing[80];
    size_t length;
    bool has_length;
} request;
static int send_all(int fd, const void *memory, size_t len) {
    const char *p = memory;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}
static void respond(int fd, int status, const char *type, const void *body, size_t size, const char *extra) {
    char header[1800];
    int n =
        snprintf(header, sizeof(header),
                 "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: "
                 "close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: "
                 "DENY\r\nReferrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'none'; "
                 "script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; base-uri "
                 "'none'; frame-ancestors 'none'; form-action 'self'\r\n%s\r\n",
                 status,
                 status == 200   ? "OK"
                 : status == 202 ? "Accepted"
                                 : "Error",
                 type, size, extra ? extra : "");
    if (n > 0 && (size_t)n < sizeof(header) && !send_all(fd, header, (size_t)n))
        send_all(fd, body, size);
}
static void json_reply(int fd, int status, json_object *j, const char *extra) {
    const char *s = json_object_to_json_string_ext(j, JSON_C_TO_STRING_PLAIN);
    respond(fd, status, "application/json; charset=utf-8", s, strlen(s), extra);
}
static void reject(int fd, int status, const char *code) {
    json_object *j = json_object_new_object();
    sb_setstr(j, "error", code);
    json_reply(fd, status, j, NULL);
    json_object_put(j);
}
int sb_http_open(sb_app *a, sb_error *e) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return sb_fail(e, "socket", "Cannot open HTTP socket");
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)a->port);
    if (inet_pton(AF_INET, a->bind, &addr.sin_addr) != 1) {
        close(fd);
        return sb_fail(e, "bind_address", "Use an IPv4 bind address");
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) || listen(fd, 16)) {
        close(fd);
        return sb_fail(e, "http_port_conflict",
                       "Cannot bind HTTP port; use --port or change config.json while stopped");
    }
    a->listen_fd = fd;
    return 0;
}
static int parse_headers(char *buffer, request *r) {
    memset(r, 0, sizeof(*r));
    char *lineend = strstr(buffer, "\r\n");
    if (!lineend)
        return -1;
    *lineend = 0;
    char version[16], extra;
    int n = sscanf(buffer, "%11s %255s %15s %c", r->method, r->path, version, &extra);
    if (n != 3 || strcmp(version, "HTTP/1.1") || strchr(r->path, '?') || strchr(r->path, '#') ||
        strchr(r->path, '%'))
        return -1;
    unsigned host_count = 0, origin_count = 0;
    char *line = lineend + 2;
    while (*line) {
        char *end = strstr(line, "\r\n");
        if (!end)
            return -1;
        if (end == line)
            break;
        *end = 0;
        char *colon = strchr(line, ':');
        if (!colon || *line == ' ' || *line == '\t')
            return -1;
        *colon++ = 0;
        while (*colon == ' ' || *colon == '\t')
            colon++;
        for (char *p = colon; *p; p++)
            if ((unsigned char)*p < 32 || (unsigned char)*p == 127)
                return -1;
        char *target = NULL;
        size_t cap = 0;
        if (!strcasecmp(line, "Host")) {
            if (host_count++)
                return -1;
            target = r->host;
            cap = sizeof(r->host);
        } else if (!strcasecmp(line, "Origin")) {
            if (origin_count++)
                return -1;
            target = r->origin;
            cap = sizeof(r->origin);
        } else if (!strcasecmp(line, "Cookie")) {
            if (*r->cookie)
                return -1;
            target = r->cookie;
            cap = sizeof(r->cookie);
        } else if (!strcasecmp(line, "X-CSRF-Token")) {
            if (*r->csrf)
                return -1;
            target = r->csrf;
            cap = sizeof(r->csrf);
        } else if (!strcasecmp(line, "X-Pairing-Key")) {
            if (*r->pairing)
                return -1;
            target = r->pairing;
            cap = sizeof(r->pairing);
        } else if (!strcasecmp(line, "Transfer-Encoding"))
            return -1;
        else if (!strcasecmp(line, "Content-Length")) {
            if (r->has_length || !*colon || strspn(colon, "0123456789") != strlen(colon))
                return -1;
            char *tail;
            unsigned long length = strtoul(colon, &tail, 10);
            if (*tail || length > SB_MAX_JSON)
                return -1;
            r->length = (size_t)length;
            r->has_length = true;
        }
        if (target) {
            if (strlen(colon) >= cap)
                return -1;
            strcpy(target, colon);
        }
        line = end + 2;
    }
    return host_count == 1 ? 0 : -1;
}
static bool valid_host(sb_app *a, int fd, const request *r) {
    if (*a->host)
        return !strcmp(a->host, r->host);
    struct sockaddr_in local = {0};
    socklen_t size = sizeof(local);
    char ip[INET_ADDRSTRLEN], expected[128];
    if (getsockname(fd, (struct sockaddr *)&local, &size) ||
        !inet_ntop(AF_INET, &local.sin_addr, ip, sizeof(ip)))
        return false;
    snprintf(expected, sizeof(expected), "%s:%u", ip, a->port);
    if (!strcmp(expected, r->host))
        return true;
    if (!strcmp(ip, "127.0.0.1")) {
        snprintf(expected, sizeof(expected), "localhost:%u", a->port);
        if (!strcmp(expected, r->host))
            return true;
    }
    return false;
}
static bool secure_equal(const char *a, const char *b) {
    return strlen(a) == 64 && strlen(b) == 64 && CRYPTO_memcmp(a, b, 64) == 0;
}
static void handle(sb_app *a, int fd) {
    struct timeval timeout = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    char header[8193];
    size_t used = 0, head = 0;
    while (used < 8192) {
        ssize_t n = recv(fd, header + used, 8192 - used, 0);
        if (n <= 0)
            return;
        if (memchr(header + used, 0, (size_t)n)) {
            reject(fd, 400, "request_nul");
            return;
        }
        used += (size_t)n;
        header[used] = 0;
        char *end = strstr(header, "\r\n\r\n");
        if (end) {
            head = (size_t)(end - header) + 4;
            break;
        }
    }
    if (!head || head > 8192) {
        reject(fd, 431, "header_limit");
        return;
    }
    char headers[8193];
    memcpy(headers, header, head);
    headers[head] = 0;
    request r;
    if (parse_headers(headers, &r)) {
        reject(fd, 400, "request_invalid");
        return;
    }
    if (!valid_host(a, fd, &r)) {
        reject(fd, 403, "host_rejected");
        return;
    }
    if (*r.origin) {
        char expected[256];
        snprintf(expected, sizeof(expected), "http://%s", r.host);
        if (strcmp(r.origin, expected)) {
            reject(fd, 403, "origin_rejected");
            return;
        }
    }
    bool get = !strcmp(r.method, "GET");
    if (strcmp(r.method, "GET") && strcmp(r.method, "POST") && strcmp(r.method, "PUT")) {
        reject(fd, 405, "method_not_allowed");
        return;
    }
    if (get && r.length) {
        reject(fd, 400, "get_body");
        return;
    }
    if (!get && (!r.has_length || !*r.origin)) {
        reject(fd, 403, "origin_required");
        return;
    }
    if (used - head > r.length) {
        reject(fd, 400, "pipelining_rejected");
        return;
    }
    char *body = calloc(r.length + 1, 1);
    if (!body) {
        reject(fd, 503, "memory");
        return;
    }
    size_t received = used - head;
    memcpy(body, header + head, received);
    while (received < r.length) {
        ssize_t n = recv(fd, body + received, r.length - received, 0);
        if (n <= 0) {
            free(body);
            return;
        }
        received += (size_t)n;
    }
    json_object *j = NULL;
    sb_error error = {0};
    if (r.length) {
        j = sb_parse(body, r.length, &error);
        if (!j || !json_object_is_type(j, json_type_object)) {
            if (j)
                json_object_put(j);
            free(body);
            reject(fd, 400, "json_invalid");
            return;
        }
    }
    free(body);
    if (get) {
        const unsigned char *asset = NULL;
        size_t len = 0;
        const char *type = "text/html; charset=utf-8";
        if (!strcmp(r.path, "/")) {
            asset = sb_index;
            len = sb_index_size;
        } else if (!strcmp(r.path, "/app.js")) {
            asset = sb_ui_script;
            len = sb_ui_script_size;
            type = "text/javascript; charset=utf-8";
        } else if (!strcmp(r.path, "/style.css")) {
            asset = sb_style;
            len = sb_style_size;
            type = "text/css; charset=utf-8";
        } else if (!strcmp(r.path, "/icons.svg")) {
            asset = sb_icons;
            len = sb_icons_size;
            type = "image/svg+xml";
        } else if (!strcmp(r.path, "/i18n/en.json")) {
            asset = sb_en;
            len = sb_en_size;
            type = "application/json";
        } else if (!strcmp(r.path, "/i18n/ru.json")) {
            asset = sb_ru;
            len = sb_ru_size;
            type = "application/json";
        }
        if (asset) {
            respond(fd, 200, type, asset, len, NULL);
            if (j)
                json_object_put(j);
            return;
        }
    }
    pthread_mutex_lock(&a->mutex);
    bool pending = !strcmp(sb_str(a->config, "auth", "pending"), "pending"),
         noauth = !strcmp(sb_str(a->config, "auth", "pending"), "none");
    const char *cookie = strstr(r.cookie, "sb_session=");
    bool session = cookie && strlen(cookie + 11) >= 64 && strlen(a->session) == 64 &&
                   CRYPTO_memcmp(cookie + 11, a->session, 64) == 0 && sb_mono() < a->session_until;
    if (get && !strcmp(r.path, "/api/v1/auth")) {
        json_object *v = json_object_new_object();
        sb_setbool(v, "pairing_required", pending);
        sb_setbool(v, "password_required", !pending && !noauth);
        sb_setbool(v, "authenticated", session || noauth);
        if (session)
            sb_setstr(v, "csrf", a->session);
        pthread_mutex_unlock(&a->mutex);
        json_reply(fd, 200, v, NULL);
        json_object_put(v);
        if (j)
            json_object_put(j);
        return;
    }
    if (!strcmp(r.method, "POST") && !strcmp(r.path, "/api/v1/auth/login")) {
        uint64_t now = sb_mono();
        bool allowed = now >= a->login_after &&
                       (pending ? secure_equal(sb_str(j, "pairing_key", ""), a->bootstrap)
                                : noauth || sb_password_check(a->config, sb_str(j, "password", "")));
        if (!allowed) {
            a->login_failures++;
            a->login_after = now + 1000 * (a->login_failures > 30 ? 30 : a->login_failures);
            pthread_mutex_unlock(&a->mutex);
            reject(fd, 429, "login_rejected");
        } else {
            sb_random(a->session, 32);
            a->session_until = now + 8 * 60 * 60 * 1000;
            a->login_failures = 0;
            a->login_after = 0;
            json_object *v = json_object_new_object();
            sb_setstr(v, "csrf", a->session);
            char cookie_header[180];
            snprintf(cookie_header, sizeof(cookie_header),
                     "Set-Cookie: sb_session=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=28800\r\n",
                     a->session);
            pthread_mutex_unlock(&a->mutex);
            json_reply(fd, 200, v, cookie_header);
            json_object_put(v);
        }
        if (j)
            json_object_put(j);
        return;
    }
    bool authenticated = session || (!pending && noauth);
    bool csrf = get || (session && secure_equal(r.csrf, a->session));
    pthread_mutex_unlock(&a->mutex);
    if (!authenticated || !csrf) {
        if (j)
            json_object_put(j);
        reject(fd, authenticated ? 403 : 401, authenticated ? "csrf_rejected" : "authentication_required");
        return;
    }
    if (!strcmp(r.path, "/api/v1/auth/logout") && !get) {
        pthread_mutex_lock(&a->mutex);
        *a->session = 0;
        a->session_until = 0;
        pthread_mutex_unlock(&a->mutex);
        json_object *v = json_object_new_object();
        json_reply(fd, 200, v, "Set-Cookie: sb_session=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0\r\n");
        json_object_put(v);
        if (j)
            json_object_put(j);
        return;
    }
    int status = 200;
    json_object *reply = sb_api(a, r.method, r.path, j, &status);
    if (reply) {
        json_reply(fd, status, reply, NULL);
        json_object_put(reply);
    } else
        reject(fd, 500, "internal_error");
    if (j)
        json_object_put(j);
}
void sb_http_serve(sb_app *a) {
    while (!atomic_load(&a->stop) && !sb_interrupted()) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(a->listen_fd, &fds);
        struct timeval timeout = {0, 200000};
        int ready = select(a->listen_fd + 1, &fds, NULL, NULL, &timeout);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (!ready)
            continue;
        int client = accept(a->listen_fd, NULL, NULL);
        if (client < 0)
            continue;
        handle(a, client);
        close(client);
    }
}
