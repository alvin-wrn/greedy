#include "media/gr_preview.h"
#include "media/gr_previewof.h"
#include "ui/gr_io_panel.h"
#include "ui/gr_dnd.h"
#include "asio/gr_buses.h"
#include "base/gr_cmd.h"
#include "base/gr_events.h"
#include "base/gr_res.h"
#include "base/gr_select.h"
#include "base/gr_settings.h"
#include "io/gr_devices.h"
#include "scene/gr_compose.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include <wctype.h>

enum { HIT_SEARCH = 1, HIT_SCROLL, HIT_NEW_BUS };
enum { KIND_TAB = 1, KIND_SECTION, KIND_ROW, KIND_POP };
enum { CMD_PREVIEW, CMD_ADD, CMD_NEW_BUS, CMD_REMOVE, CMD_REMOVE_SURE, CMD_KEEP, CMD_REFRESH };
enum { TAB_ASIO, TAB_AUDIO, TAB_VIDEO, TABS };

/* A section lists one kind of resource; need and refuse pick among them by state (all, if both are 0) */
typedef struct Section { GrResKind kind; const wchar_t* title; GrIconId icon; int tab; uint32_t need, refuse; int id; } Section;
static const Section kSections[] = {
    { GR_RES_ASIO_BUS,       L"GREEDY BUSES",       GR_ICON_BUS,      TAB_ASIO,  0, 0, GR_RES_ASIO_BUS },
    { GR_RES_ASIO,           L"ASIO DRIVERS",       GR_ICON_BUS,      TAB_ASIO,  0, 0, GR_RES_ASIO },
    { GR_RES_AUDIO_IN,       L"INPUTS",             GR_ICON_MIC,      TAB_AUDIO, 0, 0, GR_RES_AUDIO_IN },
    { GR_RES_AUDIO_OUT,      L"OUTPUTS",            GR_ICON_SPEAKER,  TAB_AUDIO, 0, 0, GR_RES_AUDIO_OUT },
    { GR_RES_AUDIO_LOOPBACK, L"SYSTEM LOOPBACKS",   GR_ICON_LOOPBACK, TAB_AUDIO, 0, 0, GR_RES_AUDIO_LOOPBACK },
    { GR_RES_APP_LOOPBACK,   L"APP LOOPBACKS",      GR_ICON_LOOPBACK, TAB_AUDIO, 0, GR_APP_BACKGROUND, GR_RES_APP_LOOPBACK },
    { GR_RES_APP_LOOPBACK,   L"BACKGROUND APPS",    GR_ICON_LOOPBACK, TAB_AUDIO, GR_APP_BACKGROUND, 0, 100 },
    { GR_RES_DISPLAY,        L"SCREENS",            GR_ICON_MONITOR,  TAB_VIDEO, 0, 0, GR_RES_DISPLAY },
    { GR_RES_WINDOW,         L"WINDOWS",            GR_ICON_WINDOW,   TAB_VIDEO, 0, 0, GR_RES_WINDOW },
    { GR_RES_CAMERA,         L"CAMERAS",            GR_ICON_CAMERA,   TAB_VIDEO, 0, 0, GR_RES_CAMERA },
};
#define SECTIONS ((int)GR_COUNT(kSections))

typedef struct Row { int section; int item; } Row;     /* item -1: the section's header */

typedef struct View {
    GrPanel    panel;
    int        tab;
    bool       folded[SECTIONS];
    GrTextBox  search;
    bool       typing;
    GrResInfo* items[SECTIONS];                        /* snapshots of the registry */
    int        count[SECTIONS], cap[SECTIONS];
    uint32_t   version;
    GR_VEC(Row) rows;
    bool       rows_dirty;
    GrResId    sel;
    GrScroll   scroll;
    float      px, py;                                 /* the press */
    GrRectF    r_search, list;
    float      row_h, head_h;
    GrPopup    pop;
    GrResInfo  pop_of;                                 /* what its menu is about (id 0: nothing) */
    int        sub_res, sub_cmd, sub_sel;
} View;

static View* view_of(GrPanel* p) { return (View*)p->ctx; }

/* ---- From the registry -------------------------------------------------------------------------- */

static void snapshot(View* v) {
    const uint32_t ver = gr_res_version();
    if (ver == v->version) return;
    v->version = ver;
    for (int s = 0; s < SECTIONS; ++s) {
        int n = gr_res_list(kSections[s].kind, v->items[s], v->cap[s], false);
        if (n > v->cap[s]) {
            const int cap = n + 16;
            GrResInfo* x = (GrResInfo*)realloc(v->items[s], (size_t)cap * sizeof(GrResInfo));
            if (x) { v->items[s] = x; v->cap[s] = cap; n = gr_res_list(kSections[s].kind, v->items[s], v->cap[s], false); }
        }
        n = GR_MIN(n, v->cap[s]);
        if (kSections[s].need | kSections[s].refuse) {           /* keep the ones of this section, in order */
            int k = 0;
            for (int i = 0; i < n; ++i) {
                const uint32_t st = v->items[s][i].state;
                if ((st & kSections[s].need) == kSections[s].need && !(st & kSections[s].refuse)) v->items[s][k++] = v->items[s][i];
            }
            n = k;
        }
        v->count[s] = n;
    }
    v->rows_dirty = true;
}

static bool matches(const View* v, const GrResInfo* r) {
    if (!v->search.len) return true;
    /* Any case, in the name or the second line */
    wchar_t a[200], q[GR_TEXT_MAX];
    int n = 0;
    for (const wchar_t* s = v->search.text; *s && n < GR_TEXT_MAX - 1; ++s) q[n++] = (wchar_t)towlower(*s);
    q[n] = 0;
    swprintf(a, 200, L"%ls %ls", r->name, r->detail);
    for (wchar_t* s = a; *s; ++s) *s = (wchar_t)towlower(*s);
    return wcsstr(a, q) != NULL;
}

static void build_rows(View* v) {
    snapshot(v);
    if (!v->rows_dirty) return;
    gr_vec_clear(&v->rows);
    for (int s = 0; s < SECTIONS; ++s) {
        if (kSections[s].tab != v->tab) continue;
        Row h = { s, -1 };
        gr_vec_push(&v->rows, h);
        if (v->folded[s] && !v->search.len) continue;
        for (int i = 0; i < v->count[s]; ++i) {
            if (!matches(v, &v->items[s][i])) continue;
            Row r = { s, i };
            gr_vec_push(&v->rows, r);
        }
    }
    v->rows_dirty = false;
}

static void on_change(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (v->panel.shown) gr_panel_damage_all(&v->panel);    /* the snapshot is taken when drawn */
}

/* ---- Drawing ------------------------------------------------------------------------------------ */

static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }

static void right_text(const GrResInfo* r, GrResKind kind, wchar_t* out, int cap) {
    out[0] = 0;
    switch (kind) {
        case GR_RES_AUDIO_IN: case GR_RES_AUDIO_LOOPBACK: case GR_RES_APP_LOOPBACK:
            if (r->rate) swprintf(out, cap, L"%u ch \x00B7 %u kHz", r->in_ch, (r->rate + 500) / 1000);
            break;
        case GR_RES_AUDIO_OUT:
            if (r->rate) swprintf(out, cap, L"%u ch \x00B7 %u kHz", r->out_ch, (r->rate + 500) / 1000);
            break;
        case GR_RES_ASIO_BUS:
            swprintf(out, cap, L"%u in \x00B7 %u out", r->in_ch, r->out_ch);
            break;
        default: break;
    }
}

static void draw_rows(View* v, GrUi* ui) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrRectF L = v->list;
    build_rows(v);
    /* Rows are all one height, headers a little taller: positions are summed as they are drawn */
    float content = 0.0f;
    for (size_t i = 0; i < v->rows.count; ++i) content += v->rows.items[i].item < 0 ? v->head_h : v->row_h;
    v->scroll.view = L.h;
    v->scroll.content = content;
    gr_scroll_clamp(&v->scroll);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    GrFont* hf = font(ui, 600, GR_SECTION_PX);
    GrFont* small = font(ui, 400, 10.5f);
    if (!f || !hf || !small) return;
    const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(L));
    const float pad = gr_px(ui, GR_PAD);
    float y = L.y - v->scroll.pos;
    for (size_t i = 0; i < v->rows.count; ++i) {
        const Row row = v->rows.items[i];
        const float h = row.item < 0 ? v->head_h : v->row_h;
        const GrRectF r = { L.x, y, L.w, h };
        y += h;
        if (r.y + r.h < L.y || r.y > L.y + L.h) continue;
        const Section* s = &kSections[row.section];
        if (row.item < 0) {
            const uint32_t id = gr_id(KIND_SECTION, (uint32_t)row.section);
            gr_hit_add(p, id, r, GR_CURSOR_HAND);
            if (!gr_canvas_visible(c, r)) continue;
            const float base = roundf(r.y + r.h - gr_px(ui, 7.0f));
            const bool open = !v->folded[row.section] || v->search.len;
            gr_draw_icon(ui, open ? GR_ICON_CHEVRON_DOWN : GR_ICON_CHEVRON_RIGHT, (GrRectF){ L.x + pad - gr_px(ui, 4.0f), base - gr_px(ui, 10.0f), gr_px(ui, 12.0f), gr_px(ui, 12.0f) }, 10.0f, GR_C_TEXT_FAINT);
            const float tx = L.x + pad + gr_px(ui, 12.0f);
            const float tw = gr_text(c, hf, tx, base, s->title, p->hot == id ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT, 0.0f);
            wchar_t n[16];
            swprintf(n, 16, L"%d", v->count[row.section]);
            gr_text(c, small, tx + tw + gr_px(ui, 6.0f), base, n, GR_C_TEXT_FAINT, 0.0f);
            continue;
        }
        const GrResInfo* it = &v->items[row.section][row.item];
        const uint32_t id = gr_id(KIND_ROW, (uint32_t)i);
        gr_hit_add(p, id, r, GR_CURSOR_ARROW);
        if (!gr_canvas_visible(c, r)) continue;
        if (it->id == v->sel) gr_canvas_rect(c, r, p->focused && !v->typing ? GR_RGBA(0x8A69F8, 0x48) : GR_C_SELECTED, 0.0f);
        else if (p->hot == id) gr_canvas_rect(c, r, GR_C_HOVER, 0.0f);
        const float ix = L.x + pad;
        GrColor ic = GR_C_TEXT_DIM;
        if (s->kind == GR_RES_ASIO && (it->state & GR_ASIO_GREEDY)) ic = GR_C_ACCENT_HI;
        if (s->kind == GR_RES_ASIO && (it->state & GR_ASIO_MISSING)) ic = GR_C_WARN;
        if (s->kind == GR_RES_APP_LOOPBACK && (it->state & GR_APP_PLAYING)) ic = GR_C_OK;
        gr_draw_icon(ui, s->icon, (GrRectF){ ix, r.y, gr_px(ui, 16.0f), gr_px(ui, 20.0f) + gr_px(ui, 4.0f) }, 12.0f, ic);
        const float tx = ix + gr_px(ui, 24.0f), right = L.x + L.w - pad;
        wchar_t rt[48];
        right_text(it, s->kind, rt, 48);
        const float rw = rt[0] ? gr_font_width(small, rt, -1) : 0.0f;
        const float b1 = roundf(r.y + gr_px(ui, 15.0f)), b2 = roundf(r.y + gr_px(ui, 30.0f));
        float nx = tx;
        if (it->is_default) {                /* the system's default: a small accent dot before the name */
            const float d = gr_px(ui, 6.0f);
            gr_canvas_rect(c, (GrRectF){ nx, b1 - gr_font_cap(f) * 0.5f - d * 0.5f, d, d }, GR_C_ACCENT, d * 0.5f);
            nx += d + gr_px(ui, 6.0f);
        }
        gr_text(c, f, nx, b1, it->name, s->need ? GR_C_TEXT_DIM : GR_C_TEXT, right - nx - (rw ? rw + gr_px(ui, 8.0f) : 0.0f));
        if (rt[0]) gr_text(c, small, right - rw, b1, rt, GR_C_TEXT_FAINT, 0.0f);
        wchar_t second[128];
        const wchar_t* tag = s->kind == GR_RES_ASIO && (it->state & GR_ASIO_GREEDY) ? L"Greedy \x00B7 "
                           : s->kind == GR_RES_APP_LOOPBACK && (it->state & GR_APP_PLAYING) ? L"Playing \x00B7 "
                           : s->kind == GR_RES_APP_LOOPBACK && (it->state & GR_APP_NO_CAPTURE) ? L"Needs Windows 11 \x00B7 "
                           : s->kind == GR_RES_WINDOW && it->state ? L"Minimised \x00B7 " : L"";
        swprintf(second, 128, L"%ls%ls", tag, it->detail);
        gr_text(c, small, tx, b2, second, GR_C_TEXT_FAINT, right - tx);
    }
    if (!v->rows.count) gr_text(c, f, L.x + pad, L.y + gr_px(ui, 20.0f), L"Nothing found", GR_C_TEXT_FAINT, 0.0f);
    gr_canvas_clip(c, outer);
    gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, L);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    View* v = view_of(p);
    build_rows(v);
    /* the selection is Greedy's (the Properties panel shows it): a row is highlighted when it is the one */
    const GrSelection s = gr_selection();
    v->sel = s.kind == GR_SEL_RESOURCE ? s.res : 0;
    const float pad = gr_px(ui, GR_PAD), x = body.x + pad, w = body.w - pad * 2.0f;
    v->row_h = gr_px(ui, 38.0f);
    v->head_h = gr_px(ui, 30.0f);
    static const wchar_t* const tabs[TABS] = { L"ASIO", L"Audio", L"Video" };
    gr_tabs(ui, p, KIND_TAB, (GrRectF){ body.x, body.y, body.w, gr_px(ui, GR_TAB_H) }, tabs, TABS, v->tab);
    gr_hit_tip_id(p, gr_id(KIND_TAB, 0), L"ASIO\nASIO drivers and Greedy's own buses: the lowest latency audio");
    gr_hit_tip_id(p, gr_id(KIND_TAB, 1), L"Audio\nMicrophones, line inputs and outputs, and what the computer plays (loopback)");
    gr_hit_tip_id(p, gr_id(KIND_TAB, 2), L"Video\nScreens, windows and cameras. Double-click one to see it in Preview; drag it into a scene");
    float y = body.y + gr_px(ui, GR_TAB_H) + gr_px(ui, 8.0f);
    const float bh = gr_px(ui, GR_CONTROL_H);
    if (v->tab == TAB_ASIO) {
        /* Greedy's buses are made here; the command lives with the bus manager */
        const int cmd = gr_cmd_find("asio.bus.add");
        const wchar_t* label = L"New bus";
        const float bw = gr_button_width(ui, label, GR_ICON_PLUS);
        v->r_search = (GrRectF){ x, y, w - bw - gr_px(ui, 6.0f), bh };
        gr_button(ui, p, HIT_NEW_BUS, (GrRectF){ x + w - bw, y, bw, bh }, label, GR_ICON_PLUS, true, cmd && gr_cmd_enabled(cmd));
        gr_hit_tip(p, L"New bus\nA Greedy bus: a virtual ASIO device other programs can play into and record from, routed by Greedy");
    } else {
        v->r_search = (GrRectF){ x, y, w, bh };
    }
    gr_textbox(ui, p, HIT_SEARCH, v->r_search, &v->search, v->tab == TAB_VIDEO ? L"Search screens, windows, cameras" : L"Search devices", GR_ICON_SEARCH, v->typing && p->focused);
    y += bh + gr_px(ui, 6.0f);
    v->list = (GrRectF){ body.x, y, body.w, fmaxf(0.0f, body.y + body.h - y) };
    draw_rows(v, ui);
    gr_popup_draw(&v->pop, ui, p, body);
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void save(View* v) {
    gr_put_int("io.tab", v->tab);
    char key[48];
    for (int s = 0; s < SECTIONS; ++s) { snprintf(key, sizeof key, "io.folded.%d", kSections[s].id); gr_put_bool(key, v->folded[s]); }
    gr_event_post(GR_EV_LAYOUT, 0, 0, NULL);
}

/* ---- The menu of a device, or of the list --------------------------------------------------------- */

static const GrResInfo* selected(View* v) {
    for (int s = 0; s < SECTIONS; ++s)
        for (int i = 0; kSections[s].tab == v->tab && i < v->count[s]; ++i) if (v->items[s][i].id == v->sel) return &v->items[s][i];
    return NULL;
}

/* What can be a layer: what gives picture or sound */
static bool addable(const GrResInfo* r) { return r->kind != GR_RES_AUDIO_OUT && r->kind != GR_RES_ASIO; }

static void open_menu(View* v, GrRectF at, const GrResInfo* r) {
    memset(&v->pop_of, 0, sizeof v->pop_of);
    if (r) v->pop_of = *r;
    gr_popup_open(&v->pop, KIND_POP, at, 0);
    GrPopItem* it;
    if (r) {
        gr_popup_heading(&v->pop, r->name);
        GrPreviewSource s;
        it = gr_popup_add(&v->pop, L"Preview", CMD_PREVIEW, gr_preview_of_res(r->id, &s));
        if (it) { it->icon = GR_ICON_EYE; wcscpy(it->detail, L"Enter"); }
        if (addable(r)) {
            const GrScene* sc = gr_scene_get(gr_studio(), gr_studio_edited());
            const GrScene* live = sc && sc->draft_of ? gr_scene_get(gr_studio(), sc->draft_of) : sc;
            it = gr_popup_add(&v->pop, L"Add to the scene", CMD_ADD, sc != NULL);
            if (it) { it->icon = GR_ICON_PLUS; swprintf(it->detail, 48, L"%.40ls", live ? live->name : L""); }
        }
        if (r->kind == GR_RES_ASIO_BUS) {
            it = gr_popup_add(&v->pop, L"Remove the bus\x2026", CMD_REMOVE, true);
            if (it) { it->icon = GR_ICON_TRASH; wcscpy(it->detail, L"Del"); }
        }
    }
    if (v->tab == TAB_ASIO) { it = gr_popup_add(&v->pop, L"New bus", CMD_NEW_BUS, true); if (it) it->icon = GR_ICON_PLUS; }
    it = gr_popup_add(&v->pop, L"Look for devices again", CMD_REFRESH, true);
    if (it) { it->icon = GR_ICON_REFRESH; wcscpy(it->detail, L"F5"); }
    gr_panel_damage_all(&v->panel);
}

/* Programs lose the bus, and it cannot be undone: asked */
static void ask_remove(View* v, GrRectF at, const GrResInfo* r) {
    wchar_t t[64];
    v->pop_of = *r;
    gr_popup_open(&v->pop, KIND_POP, at, 0);
    swprintf(t, 64, L"Remove %.40ls for good?", r->name);
    gr_popup_heading(&v->pop, t);
    GrPopItem* it = gr_popup_add(&v->pop, L"Remove it", CMD_REMOVE_SURE, true);
    if (it) { it->icon = GR_ICON_TRASH; wcscpy(it->tip, L"The programs that use it lose it. This cannot be undone"); }
    gr_popup_add(&v->pop, L"Keep it", CMD_KEEP, true);
    gr_panel_damage_all(&v->panel);
}

static void preview(GrResId id) { GrPreviewSource s; if (gr_preview_of_res(id, &s)) gr_preview_show(&s); }

static void run(View* v, int cmd) {
    const GrRectF at = v->pop.anchor;
    switch (cmd) {
        case CMD_PREVIEW: preview(v->pop_of.id); break;
        case CMD_ADD: {
            GrProduction* P = gr_studio();
            const GrObjId scene = gr_studio_edited(), src = gr_scene_get(P, scene) ? gr_compose_source(P, v->pop_of.id, NULL) : 0;
            const GrObjId l = src ? gr_compose_add(P, scene, src) : 0;
            if (l) gr_select_object(GR_OBJ_LAYER, l, scene);
            break;
        }
        case CMD_NEW_BUS: gr_cmd_run_name("asio.bus.add", 0); break;
        case CMD_REMOVE: ask_remove(v, at, &v->pop_of); break;
        case CMD_REMOVE_SURE: gr_select_clear(); gr_cmd_run_name("asio.bus.remove", (int64_t)v->pop_of.ext); break;
        case CMD_REFRESH: gr_devices_refresh(GR_DEV_ALL); break;
        default: break;
    }
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)ctrl;
    View* v = view_of(p);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) run(v, cmd); gr_panel_damage_all(p); return; }
    v->px = x;
    v->py = y;
    const bool was = v->typing;
    v->typing = id == HIT_SEARCH;
    if (was != v->typing) gr_panel_damage(p, v->r_search);

    switch (gr_id_kind(id)) {
        case KIND_TAB:
            v->tab = (int)gr_id_index(id);
            v->rows_dirty = true;
            v->scroll.pos = 0.0f;
            save(v);
            gr_panel_damage_all(p);
            return;
        case KIND_SECTION:
            v->folded[gr_id_index(id)] = !v->folded[gr_id_index(id)];
            v->rows_dirty = true;
            save(v);
            gr_panel_damage(p, v->list);
            return;
        case KIND_ROW: {
            const uint32_t i = gr_id_index(id);
            if (i < v->rows.count && v->rows.items[i].item >= 0) {
                const GrResInfo* it = &v->items[v->rows.items[i].section][v->rows.items[i].item];
                v->sel = it->id;
                gr_select_resource(it->id);
                if (clicks == 2) preview(it->id);
            }
            gr_panel_damage(p, v->list);
            return;
        }
    }
    switch (id) {
        case HIT_SEARCH:  gr_textbox_click(&v->search, &p->ui, v->r_search, x, shift, clicks); gr_panel_damage(p, v->r_search); break;
        case HIT_SCROLL:  gr_scroll_press(&v->scroll, &p->ui, v->list, y); gr_panel_damage(p, v->list); break;

    }
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    if (gr_dnd_end(p, x, y)) { gr_panel_damage_all(p); return; }
    if (id == HIT_NEW_BUS && inside) gr_cmd_run_name("asio.bus.add", 0);     /* the new bus is selected, and shows in Properties */
    gr_panel_damage_all(p);
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    if (gr_id_kind(id) == KIND_ROW) {
        /* A device dragged out: into a scene, its layers... */
        const uint32_t i = gr_id_index(id);
        if (!gr_dnd_active(p) && fabsf(x - v->px) + fabsf(y - v->py) > gr_px(&p->ui, 6.0f) && i < v->rows.count && v->rows.items[i].item >= 0) {
            const GrResInfo* it = &v->items[v->rows.items[i].section][v->rows.items[i].item];
            GrDragItem d;
            memset(&d, 0, sizeof d);
            d.kind = GR_DRAG_RES;
            d.res = it->id;
            wcsncpy(d.name, it->name, 127);
            gr_dnd_begin(p, &d);
        }
        gr_dnd_move(p, x, y);
        return;
    }
    if (id == HIT_SEARCH) { gr_textbox_drag(&v->search, &p->ui, v->r_search, x); gr_panel_damage(p, v->r_search); }
    else if (id == HIT_SCROLL && gr_scroll_drag(&v->scroll, &p->ui, v->list, y)) gr_panel_damage(p, v->list);
}

static void context(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    const uint32_t i = gr_id_index(id);
    gr_popup_close(&v->pop);
    gr_panel_damage_all(p);
    if (!gr_rectf_has(v->list, x, y)) return;
    const GrResInfo* r = NULL;
    if (gr_id_kind(id) == KIND_ROW && i < v->rows.count && v->rows.items[i].item >= 0) {
        r = &v->items[v->rows.items[i].section][v->rows.items[i].item];
        v->sel = r->id;
        v->typing = false;
        gr_select_resource(r->id);
    }
    open_menu(v, (GrRectF){ x, y, 1.0f, 1.0f }, r);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    View* v = view_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    if (!gr_rectf_has(v->list, x, y)) return false;
    if (gr_scroll_by(&v->scroll, dy)) gr_panel_damage(p, v->list);
    return true;
}

static void searched(View* v) { v->rows_dirty = true; v->scroll.pos = 0.0f; gr_panel_damage_all(&v->panel); }

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    View* v = view_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (ctrl && vk == 'F') { v->typing = true; gr_panel_damage(p, v->r_search); return true; }
    if (ctrl && vk == VK_TAB) { v->tab = (v->tab + (shift ? TABS - 1 : 1)) % TABS; v->rows_dirty = true; save(v); gr_panel_damage_all(p); return true; }
    if (v->typing) {
        if (vk == VK_ESCAPE) { if (v->search.len) { gr_textbox_set(&v->search, L""); searched(v); } else { v->typing = false; gr_panel_damage_all(p); } return true; }
        bool moved = false;
        if (gr_textbox_key(&v->search, vk, ctrl, shift, &moved)) { searched(v); return true; }
        if (moved) { gr_panel_damage(p, v->r_search); return true; }
        return vk != VK_TAB;
    }
    if (vk == VK_F5) { gr_devices_refresh(GR_DEV_ALL); return true; }
    if (vk == VK_RETURN && v->sel) { preview(v->sel); return true; }
    if (vk == VK_DELETE) {
        const GrResInfo* r = selected(v);
        if (r && r->kind == GR_RES_ASIO_BUS) {
            GrRectF at = { v->list.x + gr_px(&p->ui, GR_PAD), v->list.y, 1.0f, 1.0f };
            for (size_t i = 0; i < v->rows.count; ++i)
                if (v->rows.items[i].item >= 0 && v->items[v->rows.items[i].section][v->rows.items[i].item].id == r->id) { const GrRectF h = gr_hit_rect(p, gr_id(KIND_ROW, (uint32_t)i)); if (h.w > 0.0f) at = h; }
            ask_remove(v, at, r);
        }
        return true;
    }
    if (vk != VK_UP && vk != VK_DOWN) return false;
    build_rows(v);
    int at = -1;
    for (size_t i = 0; i < v->rows.count; ++i)
        if (v->rows.items[i].item >= 0 && v->items[v->rows.items[i].section][v->rows.items[i].item].id == v->sel) at = (int)i;
    for (int i = at + (vk == VK_DOWN ? 1 : -1); i >= 0 && i < (int)v->rows.count; i += vk == VK_DOWN ? 1 : -1)
        if (v->rows.items[i].item >= 0) { v->sel = v->items[v->rows.items[i].section][v->rows.items[i].item].id; gr_select_resource(v->sel); break; }
    gr_panel_damage(p, v->list);
    return true;
}

static bool chr(GrPanel* p, wchar_t c) {
    View* v = view_of(p);

    if (!v->typing) { if (c < 32) return false; v->typing = true; }
    if (gr_textbox_char(&v->search, c)) { searched(v); return true; }
    return c >= 32;
}

GrPanel* gr_io_panel_create(void) {
    View* v = (View*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->tab = GR_CLAMP(gr_set_int("io.tab", TAB_AUDIO), 0, TABS - 1);
    char k[48];
    for (int s = 0; s < SECTIONS; ++s) { snprintf(k, sizeof k, "io.folded.%d", kSections[s].id); v->folded[s] = gr_set_bool(k, kSections[s].kind == GR_RES_WINDOW || kSections[s].need); }
    v->version = UINT32_MAX;
    v->rows_dirty = true;
    v->sub_res = gr_event_subscribe(GR_EV_RESOURCE, on_change, v);
    v->sub_cmd = gr_event_subscribe(GR_EV_DEVICES, on_change, v);
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_change, v);
    GrPanel* p = &v->panel;
    p->id = "io";
    p->title = L"I/O Browser";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->release = release;
    p->drag = drag;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->context = context;
    return p;
}

void gr_io_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    gr_event_unsubscribe(v->sub_res);
    gr_event_unsubscribe(v->sub_cmd);
    gr_event_unsubscribe(v->sub_sel);
    for (int s = 0; s < SECTIONS; ++s) free(v->items[s]);
    gr_vec_free(&v->rows);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
