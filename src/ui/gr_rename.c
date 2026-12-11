#include "ui/gr_rename.h"
#include "scene/gr_studio.h"
#include <stdio.h>
#include <wchar.h>

static void* object(const GrRename* e) {
    GrProduction* P = gr_studio();
    switch (e->type) {
        case GR_OBJ_SCENE:  return gr_scene_get(P, e->id);
        case GR_OBJ_TASK:   return gr_task_get(P, e->id);
        case GR_OBJ_SOURCE: return gr_src_get(P, e->id);
        case GR_OBJ_LAYER:  { GrScene* sc = gr_scene_get(P, e->scene); return sc ? gr_layer_get(sc, e->id, NULL) : NULL; }
        default:            return NULL;
    }
}

static const wchar_t* name_of(const GrRename* e, const void* o) {
    switch (e->type) {
        case GR_OBJ_SCENE:  return ((const GrScene*)o)->name;
        case GR_OBJ_TASK:   return ((const GrTask*)o)->name;
        case GR_OBJ_SOURCE: return ((const GrSource*)o)->name;
        default:            return ((const GrLayer*)o)->name;
    }
}

void gr_rename_start(GrRename* e, GrPanel* p, uint32_t hit, GrObjType type, GrObjId id, GrObjId scene) {
    if (e->on) gr_rename_end(e, p, true);
    e->type = type;
    e->id = id;
    e->scene = scene;
    e->hit = hit;
    const void* o = object(e);
    if (!o) return;
    e->on = true;
    gr_textbox_set(&e->box, name_of(e, o));
    e->box.anchor = 0;                  /* all of it, to write over */
    e->box.caret = e->box.len;
    gr_panel_damage_all(p);
}

bool gr_rename_is(const GrRename* e, GrObjType type, GrObjId id) { return e->on && e->type == type && e->id == id; }

void gr_rename_end(GrRename* e, GrPanel* p, bool keep) {
    if (!e->on) return;
    e->on = false;
    gr_panel_damage_all(p);
    void* o = keep ? object(e) : NULL;
    const wchar_t* s = e->box.text;
    while (*s == L' ') s++;
    if (!o || !*s || !wcscmp(s, name_of(e, o))) return;
    GrProduction* P = gr_studio();
    /* Scenes and tasks are called by their name: two with one name would be told apart by no one */
    const GrScene* sc = e->type == GR_OBJ_SCENE ? gr_scene_find(P, s) : NULL;
    const GrTask* t = e->type == GR_OBJ_TASK ? gr_task_find(P, s) : NULL;
    if ((sc && sc->id != e->id) || (t && t->id != e->id)) {
        swprintf(P->error, 160, L"There is another %ls called \x201C%.60ls\x201D: choose another name", sc ? L"scene" : L"task", s);
        return;
    }
    P->error[0] = 0;
    gr_prop_set(P, e->type, o, gr_prop_find(e->type, "name"), s);
}

void gr_rename_draw(GrRename* e, GrUi* ui, GrPanel* p, GrRectF r) {
    e->r = r;
    gr_textbox(ui, p, e->hit, r, &e->box, L"name", GR_ICON_COUNT, p->focused);
    gr_hit_tip(p, L"Enter gives the name; Esc leaves it as it was");
}

bool gr_rename_press(GrRename* e, GrPanel* p, uint32_t id, float x, int clicks, bool shift) {
    if (!e->on) return false;
    if (id != e->hit) { gr_rename_end(e, p, true); return false; }
    gr_textbox_click(&e->box, &p->ui, e->r, x, shift, clicks);
    gr_panel_damage(p, e->r);
    return true;
}

bool gr_rename_drag(GrRename* e, GrPanel* p, uint32_t id, float x) {
    if (!e->on || id != e->hit) return false;
    gr_textbox_drag(&e->box, &p->ui, e->r, x);
    gr_panel_damage(p, e->r);
    return true;
}

bool gr_rename_key(GrRename* e, GrPanel* p, UINT vk, bool ctrl, bool shift) {
    if (!e->on) return false;
    if (vk == VK_RETURN || vk == VK_TAB) gr_rename_end(e, p, true);
    else if (vk == VK_ESCAPE) gr_rename_end(e, p, false);
    else { bool moved; gr_textbox_key(&e->box, vk, ctrl, shift, &moved); }
    gr_panel_damage_all(p);
    return true;
}

bool gr_rename_chr(GrRename* e, GrPanel* p, wchar_t c) {
    if (!e->on) return false;
    gr_textbox_char(&e->box, c);
    gr_panel_damage_all(p);
    return true;
}