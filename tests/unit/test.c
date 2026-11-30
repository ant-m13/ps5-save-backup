#include "sb.h"
#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <archive.h>
#include <archive_entry.h>

bool sb_interrupted(void) {
    return false;
}
static unsigned assertions;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        assertions++;                                                                                        \
        if (!(x)) {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                     \
            abort();                                                                                         \
        }                                                                                                    \
    } while (0)
static void write_file(const char *path, const void *data, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0);
    CHECK(write(fd, data, n) == (ssize_t)n);
    CHECK(!close(fd));
}
static void test_paths(void) {
    const char *bad[] = {"../a",  "/a", "a/../b", "a//b", "a/./b", "a\\b", "a:b",
                         "a%2fb", "a/", "a.",     "a ",   "",      "a\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        CHECK(!sb_relative(bad[i]));
    CHECK(sb_relative("PS5SaveBackup/v1/Русский/slot-1.zip"));
    CHECK(sb_id("PPSA12345"));
    CHECK(!sb_id("a/b"));
    char hash[65];
    CHECK(!sb_hash("abc", 3, hash));
    CHECK(!strcmp(hash, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    sb_error e = {0};
    json_object *j = sb_parse("{\"a\":1}", 7, &e);
    CHECK(j);
    json_object_put(j);
    CHECK(!sb_parse("{}{}", 4, &e));
    CHECK(!sb_parse("{\"x\":NaN}", 9, &e));
    CHECK(!sb_parse("{\"a\":1,}", 8, &e));
    const char *unicode = "{\"file\":\"прогресс.dat\",\"account\":null}";
    j = sb_parse(unicode, strlen(unicode), &e);
    CHECK(j);
    json_object_put(j);
    CHECK(!sb_parse("{\"x\":1,\"x\":2}", 13, &e));
}
static void test_lock(const char *root) {
    sb_error e = {0};
    int fd = sb_lock(root, &e);
    CHECK(fd >= 0);
    CHECK(!sb_lock_probe(fd, &e));
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) {
        close(fd);
        int other = sb_lock(root, &e);
        if (other >= 0)
            close(other);
        _exit(other < 0 && !strcmp(e.code, "already_running") ? 0 : 1);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status));
    close(fd);
    fd = sb_lock(root, &e);
    CHECK(fd >= 0);
    close(fd);
}
static void test_crypto(const char *root) {
    char in[SB_PATH], enc[SB_PATH], out[SB_PATH], bad[SB_PATH];
    sb_path(in, sizeof(in), root, "plain");
    sb_path(enc, sizeof(enc), root, "cipher");
    sb_path(out, sizeof(out), root, "roundtrip");
    sb_path(bad, sizeof(bad), root, "bad");
    unsigned char *data = malloc(2 * SB_CHUNK + 19);
    CHECK(data);
    for (size_t i = 0; i < 2 * SB_CHUNK + 19; i++)
        data[i] = (unsigned char)(i * 17);
    write_file(in, data, 2 * SB_CHUNK + 19);
    free(data);
    sb_error e = {0};
    CHECK(!sb_crypt_file(in, enc, "long-test-password", false, &e));
    CHECK(!sb_crypt_file(enc, out, "long-test-password", true, &e));
    char h1[65], h2[65];
    CHECK(!sb_hash_file(in, h1, NULL, &e));
    CHECK(!sb_hash_file(out, h2, NULL, &e));
    CHECK(!strcmp(h1, h2));
    CHECK(sb_crypt_file(enc, bad, "incorrect-password", true, &e));
    CHECK(access(bad, F_OK));
    int fd = open(enc, O_RDWR);
    CHECK(fd >= 0);
    unsigned char altered = 0x7f;
    CHECK(pwrite(fd, &altered, 1, 80) == 1);
    close(fd);
    CHECK(sb_crypt_file(enc, bad, "long-test-password", true, &e));
    CHECK(access(bad, F_OK));
    unlink(enc);
    CHECK(!sb_crypt_file(in, enc, "long-test-password", false, &e));
    struct stat st;
    CHECK(!stat(enc, &st));
    CHECK(!truncate(enc, st.st_size - 1));
    CHECK(sb_crypt_file(enc, bad, "long-test-password", true, &e));
    CHECK(access(bad, F_OK));
    json_object *config = json_object_new_object();
    CHECK(!sb_password_set(config, "test-password", &e));
    CHECK(sb_password_check(config, "test-password"));
    CHECK(!sb_password_check(config, "wrong"));
    json_object_put(config);
}
static void malicious_zip(const char *path, const char *name) {
    struct archive *a = archive_write_new();
    CHECK(archive_write_set_format_zip(a) == ARCHIVE_OK);
    CHECK(archive_write_open_filename(a, path) == ARCHIVE_OK);
    struct archive_entry *e = archive_entry_new();
    archive_entry_set_pathname(e, name);
    archive_entry_set_filetype(e, AE_IFREG);
    archive_entry_set_perm(e, 0600);
    archive_entry_set_size(e, 2);
    CHECK(archive_write_header(a, e) == ARCHIVE_OK);
    CHECK(archive_write_data(a, "{}", 2) == 2);
    archive_entry_free(e);
    CHECK(archive_write_close(a) == ARCHIVE_OK);
    archive_write_free(a);
}
static void test_archive(const char *root) {
    sb_app app = {0};
    app.fixture = true;
    snprintf(app.device_id, sizeof(app.device_id), "device1");
    app.config = json_object_new_object();
    sb_setstr(app.config, "device_id", "device1");
    sb_save save = {0};
    snprintf(save.user, sizeof(save.user), "user1");
    snprintf(save.title, sizeof(save.title), "PPSA12345");
    snprintf(save.slot, sizeof(save.slot), "slot1");
    sb_path(save.root, sizeof(save.root), root, "save");
    CHECK(!sb_mkdirs(save.root, 0700));
    char path[SB_PATH], archive[SB_PATH], extract[SB_PATH];
    sb_path(path, sizeof(path), save.root, "progress.dat");
    write_file(path, "progress", 8);
    sb_error e = {0};
    CHECK(!sb_save_collect(&save, &e));
    CHECK(save.count == 1);
    json_object *m = sb_manifest(&app, &save, "version1", "encrypted");
    sb_path(archive, sizeof(archive), root, "archive.zip");
    CHECK(!sb_archive_create(&save, m, archive, &e));
    json_object *read = NULL;
    CHECK(!sb_archive_verify(archive, &read, &e));
    CHECK(!strcmp(sb_str(read, "backup_id", ""), "version1"));
    json_object_put(read);
    sb_path(extract, sizeof(extract), root, "extracted");
    CHECK(!sb_mkdirs(extract, 0700));
    CHECK(!sb_archive_extract(archive, extract, &e));
    char target[SB_PATH], h1[65], h2[65];
    sb_path(target, sizeof(target), extract, "progress.dat");
    CHECK(!sb_hash_file(path, h1, NULL, &e));
    CHECK(!sb_hash_file(target, h2, NULL, &e));
    CHECK(!strcmp(h1, h2));
    CHECK(sb_archive_extract(archive, extract, &e));
    char evil[SB_PATH];
    sb_path(evil, sizeof(evil), root, "evil.zip");
    malicious_zip(evil, "../escape");
    memset(&e, 0, sizeof(e));
    CHECK(sb_archive_verify(evil, NULL, &e));
    char symlinkpath[SB_PATH];
    sb_path(symlinkpath, sizeof(symlinkpath), save.root, "link");
    CHECK(!symlink(path, symlinkpath));
    CHECK(sb_save_collect(&save, &e));
    unlink(symlinkpath);
    struct stat st;
    CHECK(!stat(archive, &st));
    CHECK(!truncate(archive, st.st_size - 1));
    CHECK(sb_archive_verify(archive, NULL, &e));
    free(save.files);
    json_object_put(m);
    json_object_put(app.config);
}
static void test_storage(const char *root) {
    char base[SB_PATH];
    sb_path(base, sizeof(base), root, "store");
    json_object *p = json_object_new_object();
    sb_setstr(p, "type", "local");
    sb_setstr(p, "path", base);
    sb_store store;
    sb_error e = {0};
    CHECK(!sb_store_init(&store, p, &e));
    char source[SB_PATH], download[SB_PATH];
    sb_path(source, sizeof(source), root, "upload");
    sb_path(download, sizeof(download), root, "download");
    write_file(source, "bytes", 5);
    CHECK(!sb_store_mkdir(&store, "PS5SaveBackup", &e));
    CHECK(!sb_store_put(&store, "PS5SaveBackup/a.pending-test", source, &e));
    CHECK(!sb_store_publish(&store, "PS5SaveBackup/a.pending-test", "PS5SaveBackup/a.zip", &e));
    CHECK(!sb_store_get(&store, "PS5SaveBackup/a.zip", download, &e));
    CHECK(sb_store_put(&store, "PS5SaveBackup/a.zip", source, &e));
    CHECK(sb_store_remove_temp(&store, "PS5SaveBackup/a.zip", &e));
    CHECK(sb_store_put(&store, "../outside", source, &e));
    char unsafe[SB_PATH];
    sb_path(unsafe, sizeof(unsafe), base, "link");
    CHECK(!symlink(root, unsafe));
    CHECK(sb_store_put(&store, "link/escaped", source, &e));
    sb_store_close(&store);
    json_object_put(p);
}
int main(void) {
    char root[] = "/tmp/savebackup-unit-XXXXXX";
    CHECK(mkdtemp(root));
    CHECK(!sb_network_init());
    test_paths();
    test_lock(root);
    test_crypto(root);
    test_archive(root);
    test_storage(root);
    printf("%u unit assertions passed (synthetic data, hardware NOT RUN)\n", assertions);
    return 0;
}
