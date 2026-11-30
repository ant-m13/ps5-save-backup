#include "sb.h"
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <errno.h>
#include <openssl/evp.h>

static int collect(sb_save *s, const char *relative, unsigned depth, sb_error *e) {
    if (depth > 24)
        return sb_fail(e, "tree_depth", "Save tree too deep");
    int fd = *relative ? sb_open_beneath(s->root, relative, O_RDONLY | O_DIRECTORY, 0, false)
                       : open(s->root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0)
        return sb_fail(e, "source_access", "Cannot open save directory");
    DIR *d = fdopendir(fd);
    if (!d) {
        close(fd);
        return -1;
    }
    struct dirent *entry;
    int r = 0;
    while ((entry = readdir(d))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        char name[SB_PATH];
        if (sb_path(name, sizeof(name), relative, entry->d_name) || !sb_relative(name)) {
            r = sb_fail(e, "unsafe_path", "Unsafe save filename");
            break;
        }
        struct stat st;
        if (fstatat(fd, entry->d_name, &st, AT_SYMLINK_NOFOLLOW)) {
            r = -1;
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            if (collect(s, name, depth + 1, e)) {
                r = -1;
                break;
            }
            continue;
        }
        if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size < 0) {
            r = sb_fail(e, "unsafe_file", "Links and special files are not supported");
            break;
        }
        if (s->count == SB_MAX_FILES || (uint64_t)st.st_size > SB_MAX_BYTES - s->bytes) {
            r = sb_fail(e, "save_limit", "Save exceeds 4096 files or 64 GiB");
            break;
        }
        sb_file *f = &s->files[s->count];
        snprintf(f->path, sizeof(f->path), "%s", name);
        f->mtime = st.st_mtime;
        int file = sb_open_beneath(s->root, name, O_RDONLY, 0, false);
        if (file < 0) {
            r = -1;
            break;
        }
        r = sb_hash_fd(file, f->sha256, &f->size, e);
        struct stat after;
        if (!r && (fstat(file, &after) || after.st_size != st.st_size || after.st_mtime != st.st_mtime ||
                   after.st_ino != st.st_ino || f->size != (uint64_t)st.st_size))
            r = sb_fail(e, "source_changed", "Save changed while hashing");
        close(file);
        if (r)
            break;
        s->bytes += f->size;
        s->count++;
    }
    closedir(d);
    return r;
}
static int compare(const void *a, const void *b) {
    return strcmp(((const sb_file *)a)->path, ((const sb_file *)b)->path);
}
int sb_save_collect(sb_save *s, sb_error *e) {
    free(s->files);
    s->files = calloc(SB_MAX_FILES, sizeof(sb_file));
    s->count = 0;
    s->bytes = 0;
    if (!s->files)
        return sb_fail(e, "memory", "Save file table allocation failed");
    if (collect(s, "", 0, e))
        return -1;
    if (!s->count)
        return sb_fail(e, "empty_save", "Save contains no regular files");
    qsort(s->files, s->count, sizeof(sb_file), compare);
    json_object *j = json_object_new_array();
    for (size_t i = 0; i < s->count; i++) {
        if (i && !strcasecmp(s->files[i - 1].path, s->files[i].path)) {
            json_object_put(j);
            return sb_fail(e, "case_collision", "Case-insensitive filename collision");
        }
        json_object *f = json_object_new_object();
        sb_setstr(f, "path", s->files[i].path);
        sb_setstr(f, "sha256", s->files[i].sha256);
        sb_setnum(f, "size", (int64_t)s->files[i].size);
        json_object_array_add(j, f);
    }
    const char *text = json_object_to_json_string_ext(j, JSON_C_TO_STRING_PLAIN);
    int r = sb_hash(text, strlen(text), s->fingerprint);
    json_object_put(j);
    return r;
}
static bool title_id(const char *s) {
    if (strlen(s) != 9 || strncmp(s, "PPSA", 4))
        return false;
    for (unsigned i = 4; i < 9; i++)
        if (s[i] < '0' || s[i] > '9')
            return false;
    return true;
}
static bool directory(const char *p) {
    struct stat st;
    return !lstat(p, &st) && S_ISDIR(st.st_mode);
}
int sb_scan(sb_app *a, sb_inventory *out, sb_error *e) {
    memset(out, 0, sizeof(*out));
    const char *base = a->fixture ? a->source : "/user/home";
    DIR *users = opendir(base);
    if (!users)
        return sb_fail(e, "discovery_access", "Cannot read local save inventory");
    out->items = calloc(512, sizeof(sb_save));
    if (!out->items) {
        closedir(users);
        return sb_fail(e, "memory", "Inventory allocation failed");
    }
    struct dirent *u;
    while ((u = readdir(users))) {
        if (!sb_id(u->d_name) || strlen(u->d_name) > 64)
            continue;
        char home[SB_PATH], saves[SB_PATH];
        if (sb_path(home, sizeof(home), base, u->d_name) || !directory(home))
            continue;
        if (a->fixture)
            snprintf(saves, sizeof(saves), "%s", home);
        else if (sb_path(saves, sizeof(saves), home, "savedata_prospero"))
            continue;
        DIR *titles = opendir(saves);
        if (!titles)
            continue;
        struct dirent *t;
        while ((t = readdir(titles))) {
            if (!title_id(t->d_name))
                continue;
            char title[SB_PATH];
            if (sb_path(title, sizeof(title), saves, t->d_name) || !directory(title))
                continue;
            DIR *slots = opendir(title);
            if (!slots)
                continue;
            struct dirent *slot;
            while ((slot = readdir(slots))) {
                if (!sb_id(slot->d_name))
                    continue;
                char path[SB_PATH];
                struct stat st;
                if (sb_path(path, sizeof(path), title, slot->d_name) || lstat(path, &st))
                    continue;
                if ((a->fixture && !S_ISDIR(st.st_mode)) || (!a->fixture && !S_ISREG(st.st_mode)))
                    continue;
                if (out->count == 512) {
                    closedir(slots);
                    closedir(titles);
                    closedir(users);
                    sb_inventory_free(out);
                    return sb_fail(e, "inventory_limit", "Inventory exceeds 512 slots; narrow scan required");
                }
                sb_save *s = &out->items[out->count++];
                snprintf(s->user, sizeof(s->user), "%s", u->d_name);
                snprintf(s->title, sizeof(s->title), "%s", t->d_name);
                snprintf(s->slot, sizeof(s->slot), "%s", slot->d_name);
                snprintf(s->root, sizeof(s->root), "%s", path);
                if (!a->fixture)
                    s->bytes = (uint64_t)st.st_size;
            }
            closedir(slots);
        }
        closedir(titles);
    }
    closedir(users);
    return 0;
}
void sb_inventory_free(sb_inventory *inv) {
    for (size_t i = 0; i < inv->count; i++)
        free(inv->items[i].files);
    free(inv->items);
    memset(inv, 0, sizeof(*inv));
}
json_object *sb_inventory_json(sb_inventory *inv) {
    json_object *j = json_object_new_array();
    for (size_t i = 0; i < inv->count; i++) {
        sb_save *s = &inv->items[i];
        json_object *v = json_object_new_object();
        sb_setstr(v, "user", s->user);
        sb_setstr(v, "title", s->title);
        sb_setstr(v, "slot", s->slot);
        sb_setnum(v, "size", (int64_t)s->bytes);
        json_object_array_add(j, v);
    }
    return j;
}
int sb_platform_idle(sb_app *a, const sb_save *s, sb_error *e) {
    (void)s;
    if (!a->fixture)
        return sb_fail(e, "native_snapshot_unverified",
                       "Native snapshot and game exclusion are not hardware verified");
    char marker[SB_PATH];
    sb_path(marker, sizeof(marker), a->source, ".active-game");
    if (access(marker, F_OK) == 0)
        return sb_fail(e, "game_active", "Fixture game is active");
    return 0;
}
json_object *sb_platform_capabilities(sb_app *a) {
    json_object *j = json_object_new_object();
#ifdef SB_PS5
    sb_setstr(j, "platform", "ps5");
#else
    sb_setstr(j, "platform", a->fixture ? "linux-fixture" : "linux");
#endif
    sb_setbool(j, "fixture", a->fixture);
    sb_setbool(j, "inventory", true);
    sb_setbool(j, "native_snapshot", a->fixture);
    sb_setbool(j, "decrypt", a->fixture);
    sb_setbool(j, "restore", a->fixture);
    sb_setbool(j, "resign", false);
    sb_setbool(j, "pfs_rebuild", false);
    sb_setbool(j, "hardware_verified", false);
    sb_setbool(j, "game_watcher", false);
    sb_setstr(j, "reason", a->fixture ? "synthetic_data_only" : "native_snapshot_unverified");
    return j;
}
void sb_notify(const char *message) {
    fprintf(stderr, "PS5 SaveBackup: %s\n", message);
}
