#include "base/gr_select.h"
#include "base/gr_events.h"
#include <string.h>
#include <wchar.h>

static GrSelection S;
static uint32_t topic;

uint32_t gr_select_topic(void) { if (!topic) topic = gr_event_topic("selection"); return topic; }

static void changed(void) {
    S.seq++;
    gr_event_post(gr_select_topic(), (uint64_t)S.kind, S.res, NULL);
}

void gr_select_resource(GrResId id) {
    if (!id) { gr_select_clear(); return; }
    if (S.kind == GR_SEL_RESOURCE && S.res == id) return;
    S.kind = GR_SEL_RESOURCE;
    S.res = id;
    S.path[0] = 0;
    changed();
}

void gr_select_file(const wchar_t* path) {
    if (!path || !path[0]) { gr_select_clear(); return; }
    if (S.kind == GR_SEL_FILE && !wcscmp(S.path, path)) return;
    S.kind = GR_SEL_FILE;
    S.res = 0;
    wcsncpy(S.path, path, MAX_PATH - 1);
    S.path[MAX_PATH - 1] = 0;
    changed();
}

void gr_select_object(int type, uint32_t id, uint32_t scene) {
    if (!id) { gr_select_clear(); return; }
    if (S.kind == GR_SEL_OBJECT && S.obj == id && S.obj_type == type) return;
    S.kind = GR_SEL_OBJECT;
    S.res = 0;
    S.path[0] = 0;
    S.obj_type = type;
    S.obj = id;
    S.scene = scene;
    changed();
}

void gr_select_clear(void) {
    if (S.kind == GR_SEL_NONE) return;
    S.kind = GR_SEL_NONE;
    S.res = 0;
    S.path[0] = 0;
    changed();
}

GrSelection gr_selection(void) { return S; }
