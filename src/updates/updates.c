#include "sb.h"
#include "assets.h"
#include <curl/curl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <ctype.h>
#include <errno.h>

typedef struct {
    char *data;
    size_t n;
} update_buffer;
static size_t collect(char *p, size_t size, size_t count, void *ctx) {
    update_buffer *b = ctx;
    if (size && count > SIZE_MAX / size)
        return 0;
    size_t n = size * count;
    if (n > SB_MAX_JSON - b->n)
        return 0;
    char *next = realloc(b->data, b->n + n + 1);
    if (!next)
        return 0;
    b->data = next;
    memcpy(next + b->n, p, n);
    b->n += n;
    next[b->n] = 0;
    return n;
}
static bool release_version(const char *tag) {
    if (*tag++ != 'v')
        return false;
    for (unsigned part = 0; part < 3; part++) {
        const char *start = tag;
        unsigned digits = 0;
        while (isdigit((unsigned char)*tag)) {
            tag++;
            if (++digits > 8)
                return false;
        }
        if (!digits || (digits > 1 && *start == '0'))
            return false;
        if (part < 2 && *tag++ != '.')
            return false;
    }
    return !*tag;
}
json_object *sb_updates_check(sb_error *e) {
    CURL *c = curl_easy_init();
    if (!c)
        return NULL;
    update_buffer b = {0};
    struct curl_blob ca = {(void *)sb_ca, sb_ca_size, CURL_BLOB_COPY};
    curl_easy_setopt(c, CURLOPT_URL, "https://api.github.com/repos/ant-m13/ps5-save-backup/releases/latest");
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &ca);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "PS5-SaveBackup/" SB_VERSION);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
    CURLcode code = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(c);
    json_object *j = NULL;
    if (code == CURLE_OK && status == 200) {
        json_object *release = sb_parse(b.data, b.n, e);
        if (release) {
            const char *tag = sb_str(release, "tag_name", "");
            if (release_version(tag)) {
                bool elf = false, sums = false;
                json_object *assets = sb_get(release, "assets");
                for (size_t i = 0; assets && i < json_object_array_length(assets); i++) {
                    const char *name = sb_str(json_object_array_get_idx(assets, i), "name", "");
                    if (!strcmp(name, "ps5-save-backup.elf"))
                        elf = true;
                    if (!strcmp(name, "SHA256SUMS.txt"))
                        sums = true;
                }
                j = json_object_new_object();
                sb_setstr(j, "version", tag);
                const char *notes = sb_str(release, "body", "");
                size_t notes_length = strlen(notes);
                if (notes_length > 16384) {
                    notes_length = 16384;
                    while (((unsigned char)notes[notes_length] & 0xc0) == 0x80)
                        notes_length--;
                }
                json_object_object_add(j, "notes", json_object_new_string_len(notes, (int)notes_length));
                sb_setbool(j, "automatic_install", false);
                sb_setbool(j, "download_available", elf && sums);
                sb_setbool(j, "signature_verified", false);
            } else
                sb_fail(e, "update_version", "Unsupported release version");
            json_object_put(release);
        }
    } else if (code == CURLE_OK && status == 404) {
        j = json_object_new_object();
        sb_setstr(j, "state", "no_release");
        sb_setbool(j, "automatic_install", false);
    } else
        sb_fail(e, "update_check_failed", "Release check failed; running application and saves unchanged");
    free(b.data);
    return j;
}
typedef struct {
    FILE *file;
    uint64_t total, limit;
    char redirect[8192];
} update_transfer;
static size_t write_update(char *p, size_t size, size_t count, void *ctx) {
    update_transfer *t = ctx;
    if (size && count > SIZE_MAX / size)
        return 0;
    size_t n = size * count;
    if (n > t->limit - t->total)
        return 0;
    size_t wrote = fwrite(p, 1, n, t->file);
    t->total += wrote;
    return wrote;
}
static size_t update_header(char *p, size_t size, size_t count, void *ctx) {
    update_transfer *t = ctx;
    if (size && count > SIZE_MAX / size)
        return 0;
    size_t n = size * count;
    if (n > 10 && !strncasecmp(p, "Location:", 9)) {
        size_t start = 9;
        while (start < n && (p[start] == ' ' || p[start] == '\t'))
            start++;
        size_t end = n;
        while (end > start && (p[end - 1] == '\r' || p[end - 1] == '\n' || p[end - 1] == ' '))
            end--;
        if (end - start >= sizeof(t->redirect))
            return 0;
        memcpy(t->redirect, p + start, end - start);
        t->redirect[end - start] = 0;
    }
    return n;
}
static bool update_origin(const char *url) {
    CURLU *u = curl_url();
    char *host = NULL, *scheme = NULL, *user = NULL, *port = NULL;
    bool ok = false;
    if (curl_url_set(u, CURLUPART_URL, url, 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_HOST, &host, 0) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK) {
        ok = !strcmp(scheme, "https") &&
             (!strcmp(host, "github.com") || !strcmp(host, "release-assets.githubusercontent.com") ||
              !strcmp(host, "objects.githubusercontent.com"));
        if (curl_url_get(u, CURLUPART_USER, &user, 0) == CURLUE_OK)
            ok = false;
        if (curl_url_get(u, CURLUPART_PORT, &port, 0) == CURLUE_OK && strcmp(port, "443"))
            ok = false;
    }
    curl_free(host);
    curl_free(scheme);
    curl_free(user);
    curl_free(port);
    curl_url_cleanup(u);
    return ok;
}
static int fetch_update(const char *initial, const char *path, uint64_t limit, sb_error *e) {
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return sb_fail(e, "update_staging", "Cannot reserve update staging file");
    FILE *file = fdopen(fd, "w+b");
    if (!file) {
        close(fd);
        return -1;
    }
    char url[8192];
    snprintf(url, sizeof(url), "%s", initial);
    int r = -1;
    for (unsigned hop = 0; hop < 5; hop++) {
        if (!update_origin(url)) {
            sb_fail(e, "update_origin", "Update redirect origin rejected");
            break;
        }
        if (ftruncate(fd, 0) || fseek(file, 0, SEEK_SET))
            break;
        update_transfer transfer = {file, 0, limit, {0}};
        CURL *c = curl_easy_init();
        if (!c)
            break;
        struct curl_blob ca = {(void *)sb_ca, sb_ca_size, CURL_BLOB_COPY};
        curl_easy_setopt(c, CURLOPT_URL, url);
        curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &ca);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 600L);
        curl_easy_setopt(c, CURLOPT_USERAGENT, "PS5-SaveBackup/" SB_VERSION);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_update);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &transfer);
        curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, update_header);
        curl_easy_setopt(c, CURLOPT_HEADERDATA, &transfer);
        CURLcode code = curl_easy_perform(c);
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_cleanup(c);
        if (code != CURLE_OK)
            break;
        if (status >= 300 && status < 400 && *transfer.redirect) {
            snprintf(url, sizeof(url), "%s", transfer.redirect);
            continue;
        }
        if (status != 200)
            break;
        r = fflush(file) || fsync(fd) ? -1 : 0;
        break;
    }
    if (fclose(file))
        r = -1;
    if (r) {
        unlink(path);
        if (!*e->code)
            sb_fail(e, "update_download", "Update download not confirmed");
    }
    return r;
}
int sb_updates_download(sb_app *a, const char *check_job, json_object **result, sb_error *e) {
    if (!sb_id(check_job))
        return sb_fail(e, "update_check_required", "Select a successful release check");
    json_object *release = NULL;
    pthread_mutex_lock(&a->mutex);
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(a->db,
                           "SELECT result FROM job_results JOIN jobs USING(id) WHERE id=? AND "
                           "kind='updates_check' AND state='complete'",
                           -1, &s, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s, 1, check_job, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(s) == SQLITE_ROW) {
            const char *text = (const char *)sqlite3_column_text(s, 0);
            release = sb_parse(text, strlen(text), e);
        }
    }
    sqlite3_finalize(s);
    pthread_mutex_unlock(&a->mutex);
    if (!release || !release_version(sb_str(release, "version", "")) ||
        !sb_bool(release, "download_available", false)) {
        if (release)
            json_object_put(release);
        return sb_fail(e, "update_check_required", "Release with ELF and checksum assets required");
    }
    const char *tag = sb_str(release, "version", "");
    char random[33], leaf[160], elf[SB_PATH], sums[SB_PATH], final[SB_PATH], url[512];
    sb_random(random, 16);
    snprintf(leaf, sizeof(leaf), "updates/%s-%s.pending.elf", tag, random);
    sb_path(elf, sizeof(elf), a->root, leaf);
    snprintf(leaf, sizeof(leaf), "updates/%s-%s.pending.sums", tag, random);
    sb_path(sums, sizeof(sums), a->root, leaf);
    snprintf(leaf, sizeof(leaf), "updates/%s-%s.elf", tag, random);
    sb_path(final, sizeof(final), a->root, leaf);
    int r = -1;
    snprintf(url, sizeof(url),
             "https://github.com/ant-m13/ps5-save-backup/releases/download/%s/SHA256SUMS.txt", tag);
    if (fetch_update(url, sums, 65536, e))
        goto done;
    FILE *f = fopen(sums, "r");
    if (!f)
        goto done;
    char line[512], expected[65] = {0};
    unsigned matches = 0;
    while (fgets(line, sizeof(line), f)) {
        char hash[65], name[256], extra;
        if (sscanf(line, "%64[0-9a-f] %255s %c", hash, name, &extra) == 2 && strlen(hash) == 64 &&
            (!strcmp(name, "ps5-save-backup.elf") || !strcmp(name, "*ps5-save-backup.elf"))) {
            snprintf(expected, sizeof(expected), "%s", hash);
            matches++;
        }
    }
    fclose(f);
    if (matches != 1) {
        sb_fail(e, "update_checksum_file", "Missing or duplicate ELF checksum");
        goto done;
    }
    snprintf(url, sizeof(url),
             "https://github.com/ant-m13/ps5-save-backup/releases/download/%s/ps5-save-backup.elf", tag);
    if (fetch_update(url, elf, 64 * 1024 * 1024, e))
        goto done;
    char actual[65];
    if (sb_hash_file(elf, actual, NULL, e) || strcmp(expected, actual)) {
        sb_fail(e, "update_checksum", "Update SHA-256 mismatch");
        goto done;
    }
    unsigned char header[64];
    int fd = open(elf, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        goto done;
    ssize_t n = read(fd, header, sizeof(header));
    close(fd);
    if (n != 64 || memcmp(header, "\177ELF\2\1", 6) || header[18] != 62 || header[19] != 0 ||
        (header[16] != 2 && header[16] != 3) || header[17] != 0) {
        sb_fail(e, "update_elf", "Update is not an AMD64 ELF64 payload");
        goto done;
    }
    if (link(elf, final) || unlink(elf) || sb_sync_parent(final)) {
        sb_fail(e, "update_publish", "Cannot publish downloaded update");
        goto done;
    }
    *result = json_object_new_object();
    sb_setstr(*result, "version", tag);
    sb_setstr(*result, "file", leaf);
    sb_setstr(*result, "sha256", actual);
    sb_setbool(*result, "signature_verified", false);
    sb_setbool(*result, "installed", false);
    r = 0;
done:
    unlink(elf);
    unlink(sums);
    json_object_put(release);
    return r;
}
