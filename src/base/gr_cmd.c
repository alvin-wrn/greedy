#include "base/gr_cmd.h"
#include "base/gr_events.h"
#include "base/gr_vec.h"
#include <string.h>

static GR_VEC(GrCmdDef) g_cmds;          /* id - 1 is the index; window thread only */

int gr_cmd_find(const char* name) {
    for (size_t i = 0; i < g_cmds.count; ++i) if (!strcmp(g_cmds.items[i].name, name)) return (int)i + 1;
    return 0;
}

int gr_cmd_add(const GrCmdDef* def) {
    const int id = gr_cmd_find(def->name);
    if (id) { g_cmds.items[id - 1] = *def; return id; }
    return gr_vec_push(&g_cmds, *def) ? (int)g_cmds.count : 0;
}

const GrCmdDef* gr_cmd_get(int id) { return id > 0 && (size_t)id <= g_cmds.count ? &g_cmds.items[id - 1] : NULL; }

bool gr_cmd_enabled(int id) {
    const GrCmdDef* c = gr_cmd_get(id);
    return c && c->run && (!c->enabled || c->enabled(c->ctx));
}

bool gr_cmd_checked(int id) {
    const GrCmdDef* c = gr_cmd_get(id);
    return c && c->checked && c->checked(c->ctx);
}

bool gr_cmd_run(int id, int64_t arg) {
    if (!gr_cmd_enabled(id)) return false;
    const GrCmdDef* c = gr_cmd_get(id);
    gr_event_post(GR_EV_COMMAND, (uint64_t)id, (uint64_t)arg, NULL);
    c->run(c->ctx, arg);
    return true;
}

bool gr_cmd_run_name(const char* name, int64_t arg) { return gr_cmd_run(gr_cmd_find(name), arg); }

int gr_cmd_for_key(UINT vk, bool ctrl, bool shift, bool alt) {
    for (size_t i = 0; i < g_cmds.count; ++i) {
        const GrCmdDef* c = &g_cmds.items[i];
        if (c->vk && c->vk == vk && c->ctrl == ctrl && c->shift == shift && c->alt == alt) return (int)i + 1;
    }
    return 0;
}

void gr_cmd_free(void) { gr_vec_free(&g_cmds); }
