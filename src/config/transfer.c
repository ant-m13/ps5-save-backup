#include "sb.h"
#include <string.h>
#include <stdlib.h>

json_object *sb_import_preview(sb_app *a, json_object *incoming, sb_error *e) {
    if (!incoming || !json_object_is_type(incoming, json_type_object) || sb_num(incoming, "schema", 0) != 1) {
        sb_fail(e, "import_schema", "Unsupported settings export");
        return NULL;
    }
    json_object *proposal = NULL;
    json_object_deep_copy(a->config, &proposal, NULL);
    if (!proposal)
        return NULL;
    const char *keys[] = {"device_name",      "language",         "theme",   "representation", "history",
                          "interval_minutes", "staging_limit_mb", "excluded"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
        json_object *v = sb_get(incoming, keys[i]);
        if (v)
            json_object_object_add(proposal, keys[i], json_object_get(v));
    }
    json_object *stores = sb_get(incoming, "storage"), *newstores = json_object_new_array();
    if (stores && !json_object_is_type(stores, json_type_array)) {
        json_object_put(proposal);
        json_object_put(newstores);
        sb_fail(e, "import_storage", "Expected storage array");
        return NULL;
    }
    for (size_t i = 0; stores && i < json_object_array_length(stores); i++) {
        json_object *p = json_object_array_get_idx(stores, i);
        const char *type = sb_str(p, "type", "");
        if (!strcmp(type, "local") || !strcmp(type, "usb"))
            continue;
        json_object *n = NULL;
        json_object_deep_copy(p, &n, NULL);
        if (!n)
            continue;
        char id[33];
        if (sb_random(id, 16)) {
            json_object_put(n);
            continue;
        }
        sb_setstr(n, "id", id);
        sb_setbool(n, "enabled", false);
        sb_setbool(n, "tested", false);
        const char *secrets[] = {"password",     "token",     "archive_password",
                                 "has_password", "has_token", "has_archive_password"};
        for (size_t k = 0; k < 6; k++)
            json_object_object_del(n, secrets[k]);
        json_object_array_add(newstores, n);
    }
    json_object_object_add(proposal, "storage", newstores);
    sb_setbool(proposal, "startup", false);
    sb_setbool(proposal, "schedule", false);
    sb_setbool(proposal, "after_game", false);
    sb_setbool(proposal, "setup_complete", false);
    sb_setbool(proposal, "paused", true);
    if (sb_config_validate(proposal, e)) {
        json_object_put(proposal);
        return NULL;
    }
    return proposal;
}
