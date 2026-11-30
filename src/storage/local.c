#include "sb.h"
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>

int sb_local_op(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size, sb_error *e) {
    const char *root = sb_str(s->config, "path", "");
    if (!strcmp(sb_str(s->config, "type", ""), "usb")) {
        char marker[SB_PATH];
        if (sb_path(marker, sizeof(marker), root, ".ps5-savebackup-volume.json"))
            return -1;
        json_object *volume = sb_read_json(marker, e);
        bool matches = volume && *sb_str(s->config, "volume_id", "") &&
                       !strcmp(sb_str(volume, "id", ""), sb_str(s->config, "volume_id", ""));
        if (volume)
            json_object_put(volume);
        if (!matches)
            return sb_fail(e, "usb_identity", "USB identity differs; explicitly reselect the volume");
    } else if (sb_mkdirs(root, 0700))
        return sb_fail(e, "storage_unavailable", "Destination missing or not writable");
    if (!strcmp(op, "mkdir")) {
        int fd = sb_open_beneath(root, key, O_RDONLY | O_DIRECTORY, 0, true);
        if (fd >= 0) {
            close(fd);
            return 0;
        }
        char child[SB_PATH];
        if (sb_path(child, sizeof(child), key, ".directory"))
            return -1;
        fd = sb_open_beneath(root, child, O_WRONLY | O_CREAT | O_EXCL, 0600, true);
        if (fd < 0 && errno != EEXIST)
            return sb_fail(e, "mkdir_failed", "Cannot create destination directory");
        if (fd >= 0)
            close(fd);
        return 0;
    }
    if (!strcmp(op, "stat")) {
        int fd = sb_open_beneath(root, key, O_RDONLY, 0, false);
        if (fd < 0)
            return sb_fail(e, errno == ENOENT ? "not_found" : "storage_access", "Cannot stat object");
        struct stat st;
        int r = fstat(fd, &st);
        close(fd);
        if (r || !S_ISREG(st.st_mode) || st.st_nlink != 1)
            return sb_fail(e, "unsafe_file", "Unsafe destination object");
        if (size)
            *size = (uint64_t)st.st_size;
        return 0;
    }
    if (!strcmp(op, "remove")) {
        char full[SB_PATH];
        if (sb_path(full, sizeof(full), root, key))
            return -1;
        int fd = sb_open_beneath(root, key, O_RDONLY, 0, false);
        if (fd < 0)
            return -1;
        close(fd);
        return unlink(full) ? sb_fail(e, "cleanup_failed", "Cannot remove temporary object") : 0;
    }
    if (!strcmp(op, "publish")) {
        char from[SB_PATH], to[SB_PATH];
        if (sb_path(from, sizeof(from), root, key) || sb_path(to, sizeof(to), root, file))
            return -1;
        int src = sb_open_beneath(root, key, O_RDONLY, 0, false);
        if (src < 0)
            return sb_fail(e, "publish_failed", "Temporary object missing");
        close(src);
        /* link is atomic no-overwrite. Refuse filesystems without hard-link support. */
        if (link(from, to)) {
            if (errno == EEXIST)
                return sb_fail(e, "already_exists", "Publication target exists");
            if (errno != EOPNOTSUPP && errno != ENOTSUP && errno != EPERM && errno != EXDEV)
                return sb_fail(e, "publish_failed", "No-overwrite publication failed");
            /* exFAT has no hard links. O_EXCL reserves the final name; a separately
             * verified commit marker controls visibility after full read-back. */
            int input = sb_open_beneath(root, key, O_RDONLY, 0, false),
                output = sb_open_beneath(root, file, O_WRONLY | O_CREAT | O_EXCL, 0600, false);
            int status = 0;
            if (input < 0 || output < 0) {
                if (input >= 0)
                    close(input);
                if (output >= 0)
                    close(output);
                return sb_fail(e, "publish_failed", "Cannot reserve non-atomic publication");
            }
            unsigned char buf[SB_CHUNK];
            ssize_t n;
            while ((n = read(input, buf, sizeof(buf))) > 0) {
                size_t used = 0;
                while (used < (size_t)n) {
                    ssize_t w = write(output, buf + used, (size_t)n - used);
                    if (w <= 0) {
                        status = -1;
                        break;
                    }
                    used += (size_t)w;
                }
                if (status)
                    break;
            }
            if (n < 0 || fsync(output))
                status = -1;
            if (close(output))
                status = -1;
            close(input);
            if (status)
                return sb_fail(e, "publish_incomplete",
                               "Incomplete uncommitted final object retained for review");
        }
        if (unlink(from) || sb_sync_parent(to))
            return sb_fail(e, "publish_uncertain", "Publication requires reconciliation");
        return 0;
    }
    bool put = !strcmp(op, "put");
    if (!put && strcmp(op, "get"))
        return sb_fail(e, "unsupported", "Unsupported local operation");
    int src = put ? open(file, O_RDONLY | O_NOFOLLOW) : sb_open_beneath(root, key, O_RDONLY, 0, false);
    if (src < 0)
        return sb_fail(e, "read_failed", "Cannot read storage object");
    struct stat st;
    if (fstat(src, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(src);
        return sb_fail(e, "unsafe_file", "Source is not an independent regular file");
    }
    if (!put && (uint64_t)st.st_size > (uint64_t)sb_num(s->config, "_read_limit", (int64_t)SB_MAX_BYTES)) {
        close(src);
        return sb_fail(e, "download_limit", "Object exceeds allowed download size");
    }
    int dst = put ? sb_open_beneath(root, key, O_WRONLY | O_CREAT | O_EXCL, 0600, true)
                  : open(file, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (dst < 0) {
        close(src);
        return sb_fail(e, "write_failed", "Destination exists or is not writable");
    }
    unsigned char buf[SB_CHUNK];
    ssize_t n;
    int r = 0;
    while ((n = read(src, buf, sizeof(buf))) > 0) {
        size_t used = 0;
        while (used < (size_t)n) {
            ssize_t w = write(dst, buf + used, (size_t)n - used);
            if (w <= 0) {
                r = -1;
                break;
            }
            used += (size_t)w;
        }
        if (r)
            break;
    }
    if (n < 0 || fsync(dst))
        r = -1;
    if (close(dst))
        r = -1;
    close(src);
    if (r)
        return sb_fail(e, "transfer_failed", "Incomplete local transfer");
    return 0;
}
json_object *sb_local_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e) {
    int fd = sb_open_beneath(sb_str(s->config, "path", ""), prefix, O_RDONLY | O_DIRECTORY, 0, false);
    if (fd < 0) {
        sb_fail(e, "storage_unavailable", "Cannot list destination");
        return NULL;
    }
    DIR *d = fdopendir(fd);
    if (!d) {
        close(fd);
        return NULL;
    }
    json_object *out = json_object_new_array();
    struct dirent *ent;
    unsigned at = 0;
    while ((ent = readdir(d))) {
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..") || !sb_relative(ent->d_name))
            continue;
        struct stat st;
        if (fstatat(fd, ent->d_name, &st, AT_SYMLINK_NOFOLLOW) ||
            (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)))
            continue;
        if (at++ < offset)
            continue;
        if (json_object_array_length(out) >= 128)
            break;
        json_object *j = json_object_new_object();
        sb_setstr(j, "name", ent->d_name);
        sb_setbool(j, "directory", S_ISDIR(st.st_mode));
        sb_setnum(j, "size", st.st_size);
        json_object_array_add(out, j);
    }
    closedir(d);
    return out;
}
int sb_local_remove_managed(sb_store *s, const char *key, sb_error *e) {
    const char *type = sb_str(s->config, "type", "");
    if (strcmp(type, "local") && strcmp(type, "usb"))
        return sb_fail(e, "delete_policy", "Network archive deletion is prohibited");
    if (!sb_relative(key) || strncmp(key, "PS5SaveBackup/v1/devices/", 23))
        return sb_fail(e, "delete_policy", "Only managed archive paths are eligible");
    char parent[SB_PATH];
    snprintf(parent, sizeof(parent), "%s", key);
    char *slash = strrchr(parent, '/');
    if (!slash)
        return -1;
    *slash++ = 0;
    int dir = sb_open_beneath(sb_str(s->config, "path", ""), parent, O_RDONLY | O_DIRECTORY, 0, false);
    if (dir < 0)
        return sb_fail(e, "cleanup_path", "Cannot open managed parent");
    struct stat st;
    if (fstatat(dir, slash, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(dir);
        return sb_fail(e, "cleanup_path", "Unsafe deletion candidate");
    }
    int r = unlinkat(dir, slash, 0);
    if (!r)
        r = fsync(dir);
    close(dir);
    return r ? sb_fail(e, "cleanup_failed", "Managed cleanup did not complete") : 0;
}
