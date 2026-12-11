#include "ui/gr_names_panel.h"
#include "base/gr_events.h"
#include "base/gr_select.h"
#include "scene/gr_names.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include "ui/gr_widgets.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_ID = 1, HIT_CLASS, HIT_RENAME, HIT_SCROLL };
enum { KIND_ROW = 1, KIND_TICK, KIND_BIN, KIND_WHO, KIND_CHIP, KIND_POP };
enum { CMD_RENAME, CMD_TICK, CMD_REMOVE };
enum { ED_NONE, ED_ID, ED_CLASS, ED_RENAME };
enum { ROW_IDS, ROW_CLASSES, ROW_ENTRY, ROW_WHO, ROW_NOTE };

typedef struct Row { int kind; int entry; GrObjType type; GrObjId id, scene; wchar_t label[96]; } Row;

typedef struct Names {
    GrPanel    panel;
    GrNameList list;
    GR_VEC(Row) rows;
    GrScroll   scroll;
    GrRectF    r_list, r_box;
    int        ed;
    GrTextBox  box;
    bool       ed_cls, open_cls;
    wchar_t    ed_old[32], open[32];            /* renamed; shown with who carries it */
    wchar_t    chips[12][32];                   /* the classes of the selected one, as drawn */
    int        nchips;
    int        sub_studio, sub_sel;
    GrPopup    pop;
} Names;

static Names* names_of(GrPanel* p) { return (Names*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }

/* What is selected, if it can have an id */
static void* chosen(GrObjType* type, GrObjId* scene) {
    const GrSelection s = gr_selection();
    GrProduction* P = gr_studio();
    if (s.kind != GR_SEL_OBJECT) return NULL;
    *type = (GrObjType)s.obj_type;
    *scene = s.scene;
    if (s.obj_type == GR_OBJ_LAYER) { GrScene* sc = gr_scene_get(P, s.scene); return sc ? gr_layer_get(sc, s.obj, NULL) : NULL; }
    if (s.obj_type == GR_OBJ_SOURCE) return gr_src_get(P, s.obj);
    if (s.obj_type == GR_OBJ_SCENE) return gr_scene_get(P, s.obj);
    return NULL;
}

static const wchar_t* name_of(GrObjType type, const void* o) {
    return type == GR_OBJ_LAYER ? ((const GrLayer*)o)->name : type == GR_OBJ_SOURCE ? ((const GrSource*)o)->name : ((const GrScene*)o)->name;
}
static const wchar_t* type_name(GrObjType t) { return t == GR_OBJ_LAYER ? L"layer" : t == GR_OBJ_SOURCE ? L"source" : L"scene"; }

/* ---- What it shows ---- */

static void build(Names* v) {
    GrProduction* P = gr_studio();
    gr_names_list(P, &v->list);
    gr_vec_clear(&v->rows);
    for (int cls = 0; cls < 2; ++cls) {
        Row h = { .kind = cls ? ROW_CLASSES : ROW_IDS };
        gr_vec_push(&v->rows, h);
        int n = 0;
        for (size_t i = 0; i < v->list.count; ++i) {
            const GrNameEntry* e = &v->list.items[i];
            if (e->cls != (cls != 0)) continue;
            n++;
            Row r = { .kind = ROW_ENTRY, .entry = (int)i };
            gr_vec_push(&v->rows, r);
            if (e->cls != v->open_cls || wcscmp(e->name, v->open)) continue;
            wchar_t t[40];
            swprintf(t, 40, L"%ls%ls", e->cls ? L"." : L"#", e->name);
            GrTargets ts;
            gr_targets(P, t, gr_studio_edited(), &ts);
            for (size_t k = 0; k < ts.n; ++k) {
                Row w = { .kind = ROW_WHO, .entry = (int)i, .type = ts.at[k].type, .id = ts.at[k].id, .scene = ts.at[k].scene };
                const GrScene* sc = w.type == GR_OBJ_LAYER ? gr_scene_get(P, w.scene) : NULL;
                const wchar_t* nm = name_of(w.type, ts.at[k].obj);
                if (sc) swprintf(w.label, 96, L"%ls / %ls", sc->name, nm[0] ? nm : L"(no name)");
                else swprintf(w.label, 96, L"%ls  %ls", nm, type_name(w.type));
                gr_vec_push(&v->rows, w);
            }
            gr_targets_free(&ts);
        }
        if (!n) { Row r = { .kind = ROW_NOTE, .entry = cls }; gr_vec_push(&v->rows, r); }
    }
}

static float row_h(GrUi* ui, const Row* r) { return gr_px(ui, r->kind <= ROW_CLASSES ? 30.0f : r->kind == ROW_WHO ? 22.0f : 26.0f); }

static void field(Names* v, GrUi* ui, uint32_t id, int ed, GrRectF r, const wchar_t* text, const wchar_t* hint) {
    if (v->ed == ed) { v->r_box = r; gr_textbox(ui, &v->panel, id, r, &v->box, hint, GR_ICON_COUNT, v->panel.focused); return; }
    static GrTextBox still;
    gr_textbox_set(&still, text);
    still.caret = still.anchor = 0;
    gr_textbox(ui, &v->panel, id, r, &still, hint, GR_ICON_COUNT, false);
}

/* The selected one's id and classes; the y below */
static float draw_chosen(Names* v, GrUi* ui, GrRectF b) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const float pad = gr_px(ui, GR_PAD), x = b.x + pad, w = b.w - pad * 2.0f, h = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 6.0f);
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fb = font(ui, 600, GR_LABEL_PX);
    float y = b.y + gr_px(ui, 10.0f);
    GrObjType type;
    GrObjId scene;
    void* o = chosen(&type, &scene);
    v->nchips = 0;
    if (!o) {
        gr_text(c, f, x, y + gr_px(ui, 14.0f), L"Select a layer, a source or a scene to give it an id", GR_C_TEXT_FAINT, w);
        return y + gr_px(ui, 30.0f);
    }
    const wchar_t* nm = name_of(type, o);
    float tx = x;
    gr_text(c, fb, tx, y + gr_px(ui, 14.0f), nm[0] ? nm : L"(no name)", GR_C_TEXT, w - gr_px(ui, 60.0f));
    tx += fminf(gr_font_width(fb, nm[0] ? nm : L"(no name)", -1), w - gr_px(ui, 60.0f)) + gr_px(ui, 8.0f);
    gr_text(c, f, tx, y + gr_px(ui, 14.0f), type_name(type), GR_C_TEXT_FAINT, 0.0f);
    y += gr_px(ui, 24.0f);
    const float lw = gr_px(ui, 56.0f);
    const float base = (h + gr_font_cap(f)) * 0.5f;
    gr_text(c, f, x, roundf(y + base), L"Id", GR_C_TEXT_DIM, lw);
    field(v, ui, HIT_ID, ED_ID, (GrRectF){ x + lw, y, w - lw, h }, gr_name_id(type, o), L"none");
    gr_hit_tip(p, L"Id\nA handle of its own, for tasks: #score acts on it wherever it is and whatever it is called. Enter applies it, empty takes it off");
    y += h + gap;
    gr_text(c, f, x, roundf(y + base), L"Classes", GR_C_TEXT_DIM, lw);
    field(v, ui, HIT_CLASS, ED_CLASS, (GrRectF){ x + lw, y, w - lw, h }, L"", L"add a class");
    gr_hit_tip(p, L"Classes\nHandles shared by several: a task on .sponsor acts on all that carry it. Enter adds one; or tick them in the list below");
    y += h + gap;
    /* Those it has */
    float cx = x + lw;
    const float ch = gr_px(ui, 20.0f);
    bool any = false;
    for (const wchar_t* s = gr_name_classes(type, o); *s && v->nchips < 12;) {
        while (*s == L' ') s++;
        int n = 0;
        wchar_t* q = v->chips[v->nchips];
        while (*s && *s != L' ') { if (n < 31) q[n++] = *s; s++; }
        q[n] = 0;
        if (!n) break;
        wchar_t lab[40];
        swprintf(lab, 40, L".%ls  \x00D7", q);
        const float cw = gr_chip_width(ui, lab, NULL);
        if (any && cx + cw > x + w) { cx = x + lw; y += ch + gr_px(ui, 4.0f); }
        gr_chip(ui, p, gr_id(KIND_CHIP, (uint32_t)v->nchips), (GrRectF){ cx, y, fminf(cw, x + w - cx), ch }, lab, NULL, true);
        gr_hit_tip(p, L"Click to take this class off it");
        cx += cw + gr_px(ui, 4.0f);
        any = true;
        v->nchips++;
    }
    return any ? y + ch + gap : y;
}

static void draw_row(Names* v, GrUi* ui, const Row* r, int i, GrRectF b, const void* o, GrObjType type) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const float pad = gr_px(ui, GR_PAD), ip = gr_px(ui, 13.0f);
    GrFont* f = font(ui, 400, GR_LABEL_PX), *fs = font(ui, 400, 10.5f);
    const float base = roundf(b.y + (b.h + gr_font_cap(f)) * 0.5f);
    if (r->kind <= ROW_CLASSES) { gr_section(ui, b.x + pad, b.y + gr_px(ui, 10.0f), b.w - pad * 2.0f, r->kind == ROW_IDS ? L"IDS" : L"CLASSES"); return; }
    if (r->kind == ROW_NOTE) { gr_text(c, fs, b.x + pad, base, r->entry ? L"None yet. A class gathers several things under one name" : L"None yet. An id is one thing's own handle", GR_C_TEXT_FAINT, b.w - pad * 2.0f); return; }
    const uint32_t id = gr_id(r->kind == ROW_WHO ? KIND_WHO : KIND_ROW, (uint32_t)i), bin = gr_id(KIND_BIN, (uint32_t)i), tick = gr_id(KIND_TICK, (uint32_t)i);
    const bool hot = p->hot == id || p->hot == bin || p->hot == tick;
    if (hot) gr_canvas_rect(c, b, GR_C_HOVER, 0.0f);
    if (r->kind == ROW_WHO) {
        gr_hit_add(p, id, b, GR_CURSOR_HAND);
        gr_hit_tip(p, L"Click to select it");
        gr_text(c, fs, b.x + pad + gr_px(ui, 36.0f), base, r->label, GR_C_TEXT_DIM, b.w - pad * 2.0f - gr_px(ui, 36.0f));
        return;
    }
    const GrNameEntry* e = &v->list.items[r->entry];
    const bool open = e->cls == v->open_cls && !wcscmp(e->name, v->open);
    if (v->ed == ED_RENAME && v->ed_cls == e->cls && !wcscmp(v->ed_old, e->name)) {
        field(v, ui, HIT_RENAME, ED_RENAME, (GrRectF){ b.x + pad, b.y + gr_px(ui, 1.0f), b.w - pad * 2.0f, b.h - gr_px(ui, 2.0f) }, e->name, L"name");
        return;
    }
    gr_hit_add(p, id, b, GR_CURSOR_ARROW);
    gr_hit_tip(p, L"Click to see who carries it; double-click (F2) to rename it everywhere, in the tasks too; Del takes it off everything");
    float x = b.x + pad;
    gr_draw_icon(ui, open ? GR_ICON_CHEVRON_DOWN : GR_ICON_CHEVRON_RIGHT, (GrRectF){ x, b.y + (b.h - ip) * 0.5f, ip, ip }, 13.0f, GR_C_TEXT_FAINT);
    x += ip + gr_px(ui, 6.0f);
    if (e->cls && o) {
        const bool on = gr_class_has(gr_name_classes(type, (void*)o), e->name);
        const float bs = gr_px(ui, 14.0f);
        const GrRectF br = { x, roundf(b.y + (b.h - bs) * 0.5f), bs, bs };
        gr_canvas_frame(c, br, on ? GR_C_ACCENT : GR_C_FIELD, gr_px(ui, 3.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), on ? GR_C_ACCENT : GR_C_FIELD_LINE);
        if (on) gr_draw_icon(ui, GR_ICON_CHECK, br, 12.0f, GR_RGB(0xFFFFFF));
        gr_hit_add(p, tick, (GrRectF){ x - gr_px(ui, 4.0f), b.y, bs + gr_px(ui, 8.0f), b.h }, GR_CURSOR_HAND);
        gr_hit_tip(p, on ? L"The selected one has this class\nClick to take it off" : L"Give this class to the selected one");
        x += bs + gr_px(ui, 8.0f);
    }
    wchar_t t[40], d[64];
    swprintf(t, 40, L"%ls%ls", e->cls ? L"." : L"#", e->name);
    float end = b.x + b.w - pad - gr_px(ui, 6.0f);
    if (hot) {
        gr_draw_icon(ui, GR_ICON_TRASH, (GrRectF){ end - ip, b.y + (b.h - ip) * 0.5f, ip, ip }, 13.0f, p->hot == bin ? GR_C_TEXT : GR_C_TEXT_FAINT);
        gr_hit_add(p, bin, (GrRectF){ end - ip - gr_px(ui, 4.0f), b.y, ip + gr_px(ui, 8.0f), b.h }, GR_CURSOR_HAND);
        gr_hit_tip(p, e->steps ? L"Take it off everything\nThe tasks that use it stay, and act on nothing until something carries it again" : L"Take it off everything");
        end -= ip + gr_px(ui, 8.0f);
    }
    if (e->steps) swprintf(d, 64, L"%d \x00B7 in tasks %d", e->uses, e->steps); else swprintf(d, 64, L"%d", e->uses);
    const float dw = gr_font_width(fs, d, -1);
    gr_text(c, fs, end - dw, base, d, e->uses ? GR_C_TEXT_FAINT : GR_C_WARN, 0.0f);
    gr_text(c, f, x, base, t, e->uses ? GR_C_TEXT : GR_C_TEXT_FAINT, end - dw - gr_px(ui, 8.0f) - x);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Names* v = names_of(p);
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    build(v);
    const float y0 = fminf(draw_chosen(v, ui, body), body.y + body.h), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_rect(c, (GrRectF){ body.x, y0, body.w, line }, GR_C_LINE, 0.0f);
    v->r_list = (GrRectF){ body.x, y0 + line, body.w, fmaxf(0.0f, body.y + body.h - y0 - line) };
    float content = gr_px(ui, 8.0f);
    for (size_t i = 0; i < v->rows.count; ++i) content += row_h(ui, &v->rows.items[i]);
    v->scroll.content = content;
    v->scroll.view = v->r_list.h;
    gr_scroll_clamp(&v->scroll);
    GrObjType type = GR_OBJ_LAYER;
    GrObjId scene;
    const void* o = chosen(&type, &scene);
    const GrRectI oc = gr_canvas_clip_push(c, gr_recti_of(v->r_list));
    float y = v->r_list.y - v->scroll.pos;
    for (size_t i = 0; i < v->rows.count; ++i) {
        const Row* r = &v->rows.items[i];
        const float h = row_h(ui, r);
        if (y + h > v->r_list.y && y < v->r_list.y + v->r_list.h) draw_row(v, ui, r, (int)i, (GrRectF){ body.x, y, body.w, h }, o, type);
        y += h;
    }
    gr_canvas_clip(c, oc);
    gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, v->r_list);
    gr_popup_draw(&v->pop, ui, p, body);
}

/* ---- Writing ---- */

static void edit(Names* v, int ed, const wchar_t* text) {
    v->ed = ed;
    gr_textbox_set(&v->box, text);
    v->box.anchor = 0;
    v->box.caret = v->box.len;
}

static void apply(Names* v) {
    GrProduction* P = gr_studio();
    const int ed = v->ed;
    v->ed = ED_NONE;
    if (ed == ED_RENAME) {
        if (!v->box.text[0]) return;
        if (gr_names_rename(P, v->ed_cls, v->ed_old, v->box.text) && v->open_cls == v->ed_cls && !wcscmp(v->open, v->ed_old)) wcsncpy(v->open, v->box.text, 31);
        return;
    }
    GrObjType type;
    GrObjId scene;
    void* o = chosen(&type, &scene);
    if (!o) return;
    if (ed == ED_ID && wcscmp(gr_name_id(type, o), v->box.text)) gr_prop_set(P, type, o, gr_prop_find(type, "id"), v->box.text);
    if (ed == ED_CLASS && v->box.text[0]) {
        wchar_t all[400];
        swprintf(all, 400, L"%ls %ls", gr_name_classes(type, o), v->box.text);
        gr_prop_set(P, type, o, gr_prop_find(type, "class"), all);
    }
}

/* The entry that is open: what the menu and the keys act on */
static const GrNameEntry* opened(Names* v) {
    for (size_t i = 0; v->open[0] && i < v->list.count; ++i) if (v->list.items[i].cls == v->open_cls && !wcscmp(v->list.items[i].name, v->open)) return &v->list.items[i];
    return NULL;
}

static void run(Names* v, int cmd) {
    const GrNameEntry* e = opened(v);
    GrObjType type;
    GrObjId scene;
    void* o = chosen(&type, &scene);
    if (!e) return;
    const GrNameEntry was = *e;
    switch (cmd) {
        case CMD_RENAME: v->ed_cls = was.cls; wcscpy(v->ed_old, was.name); edit(v, ED_RENAME, was.name); break;
        case CMD_TICK: if (o) gr_class_set(gr_studio(), type, o, was.name, !gr_class_has(gr_name_classes(type, o), was.name)); break;
        case CMD_REMOVE: v->open[0] = 0; gr_names_rename(gr_studio(), was.cls, was.name, L""); break;
        default: break;
    }
}

static void context(GrPanel* p, uint32_t id, float x, float y) {
    Names* v = names_of(p);
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    gr_popup_close(&v->pop);
    if (v->ed) apply(v);
    if ((kind == KIND_ROW || kind == KIND_BIN || kind == KIND_TICK) && idx < v->rows.count && (size_t)v->rows.items[idx].entry < v->list.count) {
        const GrNameEntry* e = &v->list.items[v->rows.items[idx].entry];
        v->open_cls = e->cls;
        wcscpy(v->open, e->name);
        GrObjType type;
        GrObjId scene;
        void* o = chosen(&type, &scene);
        gr_popup_open(&v->pop, KIND_POP, (GrRectF){ x, y, 1.0f, 1.0f }, 0);
        GrPopItem* it = gr_popup_add(&v->pop, L"Rename everywhere", CMD_RENAME, true);
        if (it) { it->icon = GR_ICON_PENCIL; wcscpy(it->detail, L"F2"); }
        if (e->cls) {
            it = gr_popup_add(&v->pop, L"On the selected one", CMD_TICK, o != NULL);
            if (it) it->checked = o && gr_class_has(gr_name_classes(type, o), e->name);
        }
        it = gr_popup_add(&v->pop, L"Take it off everything", CMD_REMOVE, true);
        if (it) { it->icon = GR_ICON_TRASH; wcscpy(it->detail, L"Del"); }
    }
    gr_panel_damage_all(p);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)ctrl;
    Names* v = names_of(p);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) run(v, cmd); gr_panel_damage_all(p); return; }
    GrObjType type;
    GrObjId scene;
    void* o = chosen(&type, &scene);
    const int want = id == HIT_ID ? ED_ID : id == HIT_CLASS ? ED_CLASS : id == HIT_RENAME ? ED_RENAME : ED_NONE;
    if (v->ed && v->ed != want) { apply(v); o = chosen(&type, &scene); }
    if (want && v->ed == want) gr_textbox_click(&v->box, &p->ui, v->r_box, x, shift, clicks);
    else if (want == ED_ID && o) edit(v, ED_ID, gr_name_id(type, o));
    else if (want == ED_CLASS && o) edit(v, ED_CLASS, L"");
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    if (kind == KIND_ROW && idx < v->rows.count && (size_t)v->rows.items[idx].entry < v->list.count) {
        const GrNameEntry* e = &v->list.items[v->rows.items[idx].entry];
        if (clicks == 2) { v->ed_cls = e->cls; wcscpy(v->ed_old, e->name); edit(v, ED_RENAME, e->name); }
        else if (v->open_cls == e->cls && !wcscmp(v->open, e->name)) v->open[0] = 0;
        else { v->open_cls = e->cls; wcscpy(v->open, e->name); }
    }
    if (id == HIT_SCROLL) gr_scroll_press(&v->scroll, &p->ui, v->r_list, y);
    gr_panel_damage_all(p);
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    Names* v = names_of(p);
    if (id == HIT_SCROLL) gr_scroll_drag(&v->scroll, &p->ui, v->r_list, y);
    else if (v->ed && (id == HIT_ID || id == HIT_CLASS || id == HIT_RENAME)) gr_textbox_drag(&v->box, &p->ui, v->r_box, x);
    else return;
    gr_panel_damage_all(p);
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)x; (void)y;
    Names* v = names_of(p);
    GrProduction* P = gr_studio();
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    if (!inside) return;
    GrObjType type;
    GrObjId scene;
    void* o = chosen(&type, &scene);
    if (kind == KIND_CHIP && o && (int)idx < v->nchips) gr_class_set(P, type, o, v->chips[idx], false);
    if ((kind == KIND_TICK || kind == KIND_BIN || kind == KIND_WHO) && idx < v->rows.count) {
        const Row r = v->rows.items[idx];
        if (kind == KIND_WHO) gr_select_object(r.type, r.id, r.scene);
        else if ((size_t)r.entry < v->list.count) {
            const GrNameEntry e = v->list.items[r.entry];
            if (kind == KIND_BIN) gr_names_rename(P, e.cls, e.name, L"");
            else if (o) gr_class_set(P, type, o, e.name, !gr_class_has(gr_name_classes(type, o), e.name));
        }
    }
    gr_panel_damage_all(p);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    Names* v = names_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    if (!gr_rectf_has(v->r_list, x, y)) return false;
    if (gr_scroll_by(&v->scroll, dy)) gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    Names* v = names_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (!v->ed) {
        if ((vk != VK_DELETE && vk != VK_F2) || !opened(v)) return false;
        run(v, vk == VK_F2 ? CMD_RENAME : CMD_REMOVE);
        gr_panel_damage_all(p);
        return true;
    }
    if (vk == VK_RETURN) { const bool more = v->ed == ED_CLASS; apply(v); if (more) edit(v, ED_CLASS, L""); }
    else if (vk == VK_ESCAPE) v->ed = ED_NONE;
    else { bool moved; gr_textbox_key(&v->box, vk, ctrl, shift, &moved); }
    gr_panel_damage_all(p);
    return true;
}

static bool chr(GrPanel* p, wchar_t c) {
    Names* v = names_of(p);
    if (!v->ed) return false;
    gr_textbox_char(&v->box, c);
    gr_panel_damage_all(p);
    return true;
}

static void on_studio(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Names*)ctx)->panel); }
static void on_sel(void* ctx, const GrEvent* e) {
    Names* v = (Names*)ctx;
    (void)e;
    if (v->ed != ED_RENAME) v->ed = ED_NONE;        /* what was being written was the other's */
    gr_panel_damage_all(&v->panel);
}

GrPanel* gr_names_panel_create(void) {
    Names* v = (Names*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_sel, v);
    GrPanel* p = &v->panel;
    p->id = "names";
    p->title = L"IDs & Classes";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->context = context;
    return p;
}

void gr_names_panel_destroy(GrPanel* p) {
    if (!p) return;
    Names* v = names_of(p);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_sel);
    gr_vec_free(&v->list);
    gr_vec_free(&v->rows);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
