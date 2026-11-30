#include "sb.h"
#include <sys/stat.h>
#ifndef SB_PS5
#include <sys/file.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>

int sb_lock(const char *root, sb_error *e) {
    if (sb_mkdirs(root, 0700))
        return sb_fail(e, "state_directory", "Cannot create private state directory");
    int fd = sb_open_beneath(root, "instance.lock", O_RDWR | O_CREAT, 0600, false);
    if (fd < 0)
        return sb_fail(e, "lock_open", "Cannot open instance lock");
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(fd);
        return sb_fail(e, "lock_unsafe", "Unsafe instance lock");
    }
#ifdef SB_PS5
    struct flock lock = {0};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    int locked = fcntl(fd, F_SETLK, &lock);
#else
    int locked = flock(fd, LOCK_EX | LOCK_NB);
#endif
    if (locked) {
        int busy = errno == EWOULDBLOCK || errno == EAGAIN || errno == EACCES;
        close(fd);
        return sb_fail(e, busy ? "already_running" : "lock_unavailable",
                       busy ? "PS5 SaveBackup уже запущен / already running" : "Exclusive lock unavailable");
    }
    return fd;
}
int sb_lock_probe(int fd, sb_error *e) {
    /* Independent-process proof on host. Fork is intentionally not assumed on PS5. */
#ifdef SB_PS5
    (void)fd;
    return sb_fail(e, "lock_hardware_unverified",
                   "PS5 exclusivity needs two independent ELF launches; native operations disabled");
#else
    struct stat st;
    if (fstat(fd, &st))
        return -1;
    /* flock on a separately opened descriptor must conflict even in the same process. */
    char name[64];
    snprintf(name, sizeof(name), "/proc/self/fd/%d", fd);
    int other = open(name, O_RDWR);
    if (other < 0)
        return sb_fail(e, "lock_probe", "Cannot probe lock");
    int r = flock(other, LOCK_EX | LOCK_NB), saved = errno;
    close(other);
    if (r == 0 || (saved != EWOULDBLOCK && saved != EAGAIN))
        return sb_fail(e, "lock_probe", "Exclusive lock is not enforced");
    return 0;
#endif
}
