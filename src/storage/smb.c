#include "sb.h"
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <string.h>

int sb_smb_init(sb_store *s, sb_error *e) {
    if (s->native)
        return 0;
    struct smb2_context *c = smb2_init_context();
    if (!c)
        return sb_fail(e, "smb_memory", "Cannot allocate SMB context");
    json_object *j = s->config;
    smb2_set_user(c, sb_str(j, "username", ""));
    smb2_set_password(c, sb_str(j, "password", ""));
    smb2_set_domain(c, sb_str(j, "domain", ""));
    /* libsmb2 6.2 exposes this setter but leaves its enum private. Value 1 is
     * NTLMSSP in tag libsmb2-6.2, include/libsmb2-private.h, enum smb2_sec.
     * Explicit selection also avoids host distro Kerberos/GSSAPI defaults. */
    enum { SB_SMB_AUTH_NTLMSSP = 1 };
    smb2_set_authentication(c, SB_SMB_AUTH_NTLMSSP);
    smb2_set_sign(c, 1);
    smb2_set_security_mode(c, SMB2_NEGOTIATE_SIGNING_ENABLED | SMB2_NEGOTIATE_SIGNING_REQUIRED);
    if (sb_bool(j, "encryption", false))
        smb2_set_seal(c, 1);
    smb2_set_version(c, (enum smb2_negotiate_version)sb_num(j, "dialect", 0));
    smb2_set_timeout(c, 30);
    int connected =
        smb2_connect_share(c, sb_str(j, "host", ""), sb_str(j, "share", ""), sb_str(j, "username", ""));
    if (connected < 0) {
#ifdef SB_TESTING
        fprintf(stderr, "Synthetic SMB fixture error: %s\n", smb2_get_error(c));
#endif
        smb2_destroy_context(c);
        return sb_fail(e, connected == -EACCES || connected == -EPERM ? "credentials" : "smb_connect",
                       "SMB authentication, signing, encryption or connection failed");
    }
    s->native = c;
    return 0;
}
void sb_smb_close(sb_store *s) {
    if (s->native) {
        smb2_disconnect_share(s->native);
        smb2_destroy_context(s->native);
        s->native = NULL;
    }
}
static int path_for(sb_store *s, const char *key, char path[SB_PATH]) {
    const char *base = sb_str(s->config, "folder", "");
    return sb_path(path, SB_PATH, base, key);
}
int sb_smb_op(sb_store *s, const char *op, const char *key, const char *file, uint64_t *size, sb_error *e) {
    if (sb_smb_init(s, e))
        return -1;
    struct smb2_context *c = s->native;
    char path[SB_PATH];
    if (path_for(s, key, path))
        return -1;
    if (!strcmp(op, "mkdir")) {
        char p[SB_PATH];
        snprintf(p, sizeof(p), "%s", path);
        for (char *x = p; *x; x++)
            if (*x == '/') {
                *x = 0;
                int r = smb2_mkdir(c, p);
                *x = '/';
                if (r && r != -EEXIST)
                    return sb_fail(e, "smb_mkdir", "Cannot create SMB parent directory");
            }
        int r = smb2_mkdir(c, p);
        return !r || r == -EEXIST ? 0 : sb_fail(e, "smb_mkdir", "Cannot create SMB directory");
    }
    if (!strcmp(op, "stat")) {
        struct smb2_stat_64 st;
        int r = smb2_stat(c, path, &st);
        if (r)
            return sb_fail(e, r == -ENOENT ? "not_found" : "smb_stat", "Cannot stat SMB object");
        if (st.smb2_type != SMB2_TYPE_FILE)
            return sb_fail(e, "unsafe_file", "Not a regular SMB file");
        if (size)
            *size = st.smb2_size;
        return 0;
    }
    if (!strcmp(op, "remove"))
        return smb2_unlink(c, path) ? sb_fail(e, "smb_cleanup", "Cannot remove temporary SMB object") : 0;
    if (!strcmp(op, "publish")) {
        char to[SB_PATH];
        if (path_for(s, file, to))
            return -1;
        struct smb2_stat_64 st;
        if (!smb2_stat(c, to, &st))
            return sb_fail(e, "already_exists", "SMB publication target exists");
        return smb2_rename(c, path, to) ? sb_fail(e, "smb_publish", "SMB rename failed") : 0;
    }
    bool put = !strcmp(op, "put");
    if (!put && strcmp(op, "get"))
        return sb_fail(e, "unsupported", "Unsupported SMB operation");
    struct smb2fh *remote = smb2_open(c, path, put ? O_WRONLY | O_CREAT | O_EXCL : O_RDONLY);
    if (!remote)
        return sb_fail(e, "smb_open", "Cannot open SMB file");
    int local = open(file, put ? O_RDONLY | O_NOFOLLOW : O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (local < 0) {
        smb2_close(c, remote);
        return sb_fail(e, "local_open", "Cannot open local transfer file");
    }
    unsigned char buf[SB_CHUNK];
    int r = 0;
    uint64_t total = 0;
    for (;;) {
        ssize_t n = put ? read(local, buf, sizeof(buf)) : smb2_read(c, remote, buf, sizeof(buf));
        if (n < 0) {
            r = -1;
            break;
        }
        if (!n)
            break;
        total += (uint64_t)n;
        if (total > (uint64_t)sb_num(s->config, "_read_limit", (int64_t)SB_MAX_BYTES)) {
            r = -1;
            break;
        }
        size_t used = 0;
        while (used < (size_t)n) {
            ssize_t w = put ? smb2_write(c, remote, buf + used, (uint32_t)((size_t)n - used))
                            : write(local, buf + used, (size_t)n - used);
            if (w <= 0) {
                r = -1;
                break;
            }
            used += (size_t)w;
        }
        if (r)
            break;
    }
    if (put) {
        if (smb2_fsync(c, remote))
            r = -1;
    } else if (fsync(local))
        r = -1;
    if (smb2_close(c, remote))
        r = -1;
    if (close(local))
        r = -1;
    if (r) {
        if (!put)
            unlink(file);
        sb_smb_close(s);
        return sb_fail(e, "smb_transfer", "Incomplete SMB transfer or flush");
    }
    return 0;
}
json_object *sb_smb_list(sb_store *s, const char *prefix, unsigned offset, sb_error *e) {
    if (sb_smb_init(s, e))
        return NULL;
    char path[SB_PATH];
    if (path_for(s, prefix, path))
        return NULL;
    struct smb2_context *c = s->native;
    struct smb2dir *d = smb2_opendir(c, path);
    if (!d) {
        sb_fail(e, "smb_list", "Cannot list SMB directory");
        return NULL;
    }
    json_object *arr = json_object_new_array();
    struct smb2dirent *entry;
    unsigned at = 0;
    while ((entry = smb2_readdir(c, d))) {
        if (!sb_relative(entry->name))
            continue;
        if (at++ < offset)
            continue;
        if (json_object_array_length(arr) >= 128)
            break;
        if (entry->st.smb2_type != SMB2_TYPE_FILE && entry->st.smb2_type != SMB2_TYPE_DIRECTORY)
            continue;
        json_object *v = json_object_new_object();
        sb_setstr(v, "name", entry->name);
        sb_setbool(v, "directory", entry->st.smb2_type == SMB2_TYPE_DIRECTORY);
        sb_setnum(v, "size", (int64_t)entry->st.smb2_size);
        json_object_array_add(arr, v);
    }
    smb2_closedir(c, d);
    return arr;
}
