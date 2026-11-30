#include "sb.h"
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <locale.h>
#include <sys/stat.h>

static volatile sig_atomic_t interrupted;
static void stop_signal(int sig) {
    (void)sig;
    interrupted = 1;
}
bool sb_interrupted(void) {
    return interrupted != 0;
}
int main(int argc, char **argv) {
    sb_app a = {0};
    a.lock_fd = -1;
    a.listen_fd = -1;
    atomic_init(&a.stop, false);
    pthread_mutex_init(&a.mutex, NULL);
    setlocale(LC_ALL, "");
    umask(0077);
#ifdef SB_PS5
    snprintf(a.root, sizeof(a.root), "/data/ps5-save-backup");
    snprintf(a.bind, sizeof(a.bind), "0.0.0.0");
#else
    snprintf(a.root, sizeof(a.root), "/tmp/ps5-save-backup");
    snprintf(a.bind, sizeof(a.bind), "127.0.0.1");
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) {
            puts(SB_VERSION);
            return 0;
        }
#ifndef SB_PS5
        if (!strcmp(argv[i], "--fixture")) {
            a.fixture = true;
            continue;
        }
        if (!strcmp(argv[i], "--state") && i + 1 < argc) {
            snprintf(a.root, sizeof(a.root), "%s", argv[++i]);
            continue;
        }
        if (!strcmp(argv[i], "--source") && i + 1 < argc) {
            snprintf(a.source, sizeof(a.source), "%s", argv[++i]);
            continue;
        }
#endif
        if (!strcmp(argv[i], "--bind") && i + 1 < argc) {
            snprintf(a.bind, sizeof(a.bind), "%s", argv[++i]);
            continue;
        }
        if (!strcmp(argv[i], "--host") && i + 1 < argc) {
            snprintf(a.host, sizeof(a.host), "%s", argv[++i]);
            continue;
        }
        if (!strcmp(argv[i], "--port") && i + 1 < argc) {
            char *end;
            unsigned long p = strtoul(argv[++i], &end, 10);
            if (*end || p < 1024 || p > 65535)
                return 2;
            a.port = (unsigned)p;
            continue;
        }
        fputs("Usage: ps5-save-backup [--port 8083] [--bind IP] [--host IP:port]\nHost only: --state PATH "
              "--fixture --source PATH\n",
              stderr);
        return 2;
    }
    if (a.fixture && !*a.source) {
        fputs("--fixture requires --source with synthetic data\n", stderr);
        return 2;
    }
    sb_error e = {0};
    int result = 1;
    bool worker = false;
    a.lock_fd = sb_lock(a.root, &e);
    if (a.lock_fd < 0) {
        sb_notify(e.detail);
        return !strcmp(e.code, "already_running") ? 3 : 1;
    }
    if (sb_lock_probe(a.lock_fd, &e)) {
#ifndef SB_PS5
        goto cleanup;
#else
        sb_log("capability_disabled", NULL, &e);
        memset(&e, 0, sizeof(e));
#endif
    }
    /* First state access occurs only after the kernel instance lock. */
    if (sb_network_init() || sb_config_load(&a, &e))
        goto cleanup;
    snprintf(a.device_id, sizeof(a.device_id), "%s", sb_str(a.config, "device_id", ""));
    if (!a.port)
        a.port = (unsigned)sb_num(a.config, "port", 8083);
    const char *folders[] = {"staging", "backups", "updates", "logs"};
    for (unsigned i = 0; i < 4; i++) {
        char p[SB_PATH];
        if (sb_path(p, sizeof(p), a.root, folders[i]) || sb_mkdirs(p, 0700))
            goto cleanup;
    }
    if (sb_random(a.bootstrap, 32) || sb_db_open(&a, &e))
        goto cleanup;
    if (sb_restore_recover(&a, &e)) {
        sb_log("restore_recovery_required", NULL, &e);
        memset(&e, 0, sizeof(e));
    }
    if (sb_http_open(&a, &e))
        goto cleanup;
    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);
    signal(SIGPIPE, SIG_IGN);
    if (!strcmp(sb_str(a.config, "auth", "pending"), "pending"))
        fprintf(stderr, "Pairing key (local console only): %s\n", a.bootstrap);
    if (pthread_create(&a.worker, NULL, sb_worker, &a)) {
        sb_fail(&e, "worker_start", "Cannot start operation worker");
        goto cleanup;
    }
    worker = true;
    fprintf(stderr, "PS5 SaveBackup %s listening on %s:%u\n", SB_VERSION, a.bind, a.port);
    sb_http_serve(&a);
    result = 0;
cleanup:
    atomic_store(&a.stop, true);
    if (a.listen_fd >= 0)
        close(a.listen_fd);
    if (worker)
        pthread_join(a.worker, NULL);
    if (a.db)
        sqlite3_close(a.db);
    if (a.config)
        json_object_put(a.config);
    if (a.import_preview)
        json_object_put(a.import_preview);
    pthread_mutex_destroy(&a.mutex);
    if (*e.code)
        sb_log("service_exit", NULL, &e);
    close(a.lock_fd);
    return result;
}
