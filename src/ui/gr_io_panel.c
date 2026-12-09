#include "media/gr_preview.h"
#include "ui/gr_io_panel.h"
#include "asio/gr_buses.h"
#include "base/gr_cmd.h"
#include "base/gr_events.h"
#include "base/gr_res.h"
#include "base/gr_settings.h"
#include "io/gr_devices.h"
#include "ui/gr_controls.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include <wctype.h>

enum { HIT_SEARCH = 1, HIT_SCROLL, HIT_NEW_BUS, HIT_ED_SCROLL, HIT_ED_NAME, HIT_REMOVE, HIT_REGISTER, HIT_CONVERT, HIT_ED_APP,
       HIT_IN = 100, HIT_OUT = 110, HIT_MAXP = 120, HIT_BUF = 130, HIT_RATE = 140, HIT_DELAY = 150 };   /* steppers: id, id+1 (-), id+2 (+) */
enum { KIND_TAB = 1, KIND_SECTION, KIND_ROW, KIND_PROGS, KIND_FMT, KIND_BUFMODE, KIND_NAMES, KIND_TIMING, KIND_PRIO, KIND_ACCESS, KIND_APP };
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
    GrRectF    r_search, list;
    float      row_h, head_h;
    int        sub_res, sub_cmd, sub_meter;
    /* The bus editor (ASIO tab, a Greedy bus selected) */
    int        bus;                                    /* -1: none */
    GrBusInfo  info;
    GrTextBox  name, app;
    bool       naming, adding;
    GrRectF    r_app;
    GrScroll   ed_scroll;
    GrRectF    editor, r_name;
    uint32_t   dragging;                               /* a stepper's value being scrubbed */
    float      drag_x;
    uint32_t   drag_from, drag_val;
    float      m_in[GR_BUS_CH_MAX], m_out[GR_BUS_CH_MAX];   /* shown levels, falling back slowly */
    float      m_prog[GR_BUS_CLIENTS];
    GrBusClientInfo progs[GR_BUS_CLIENTS];
    int        nprogs;
    bool       watching;
    bool       select_new;                         /* New bus pressed: select it when it shows */
    uint8_t    had_bus[GR_BUS_MAX];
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
    if (v->select_new)
        for (int i = 0; i < v->count[0]; ++i)
            if (v->items[0][i].ext < GR_BUS_MAX && !v->had_bus[v->items[0][i].ext]) { v->sel = v->items[0][i].id; v->select_new = false; break; }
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

/* ---- The bus editor ----------------------------------------------------------------------------- */

static const uint32_t kRates[] = { 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000 };
#define RATES ((int)GR_COUNT(kRates))

/* The selected row's bus, if it is one of Greedy's */
static int selected_bus(View* v) {
    if (v->tab != TAB_ASIO) return -1;
    for (int i = 0; i < v->count[0]; ++i) if (v->items[0][i].id == v->sel) return (int)v->items[0][i].ext;
    return -1;
}

/* A stepper's value: what it shows and the steps it takes */
static uint32_t step_value(const GrBusConfig* c, uint32_t id) {
    switch (id) {
        case HIT_IN: return c->in_ch;
        case HIT_OUT: return c->out_ch;
        case HIT_MAXP: return c->max_clients;
        case HIT_BUF: return c->buffer ? c->buffer : 256;
        case HIT_RATE: return c->rate;
        case HIT_DELAY: return c->delay_us / 1000u;
    }
    return 0;
}
static void step_set(GrBusConfig* c, uint32_t id, uint32_t v) {
    switch (id) {
        case HIT_IN: c->in_ch = GR_CLAMP(v, 1u, (uint32_t)GR_BUS_CH_MAX); break;
        case HIT_OUT: c->out_ch = GR_CLAMP(v, 1u, (uint32_t)GR_BUS_CH_MAX); break;
        case HIT_MAXP: c->max_clients = GR_CLAMP(v, 2u, (uint32_t)GR_BUS_CLIENTS); break;
        case HIT_BUF: c->buffer = GR_CLAMP(v, (uint32_t)GR_BUS_BUF_MIN, (uint32_t)GR_BUS_BUF_MAX); break;
        case HIT_RATE: c->rate = v; break;
        case HIT_DELAY: c->delay_us = GR_MIN(v, 2000u) * 1000u; break;
    }
}
/* One step: channels and programs by one, buffers by powers of two, rates through the standard ones */
static uint32_t step_next(uint32_t id, uint32_t v, int dir) {
    if (id == HIT_BUF) { uint32_t p = 16; while (p < v) p <<= 1; if (dir > 0) return p == v ? p << 1 : p; return p == v ? p >> 1 : p >> 1; }
    if (id == HIT_RATE) {
        int at = 0;
        for (int i = 0; i < RATES; ++i) if (kRates[i] <= v) at = i;
        at = GR_CLAMP(at + dir, 0, RATES - 1);
        return kRates[at];
    }
    return dir > 0 ? v + 1 : (v ? v - 1 : 0);
}
static void step_text(uint32_t id, uint32_t v, wchar_t* out, int cap) {
    if (id == HIT_RATE) swprintf(out, cap, v % 1000 ? L"%.1f kHz" : L"%.0f kHz", v / 1000.0);
    else if (id == HIT_DELAY) swprintf(out, cap, L"%u ms", v);
    else swprintf(out, cap, L"%u", v);
}

static void apply(View* v, const GrBusConfig* c) {
    if (v->bus < 0) return;
    gr_bus_set((uint32_t)v->bus, c);
    gr_bus_get((uint32_t)v->bus, &v->info);
    gr_panel_damage(&v->panel, v->editor);
}

static void commit_name(View* v) {
    if (!v->naming) return;
    v->naming = false;
    if (v->bus < 0 || !v->name.len) return;
    GrBusConfig c = v->info.cfg;
    lstrcpynW(c.name, v->name.text, 32);
    apply(v, &c);
}

/* Levels on a dB scale (-60..0), as a fraction of a bar */
static float level(float peak) { return peak <= 0.001f ? 0.0f : GR_CLAMP(1.0f + 20.0f * log10f(peak) / 60.0f, 0.0f, 1.0f); }
static GrColor level_color(float l) { return l > 0.97f ? GR_C_WARN : l > 0.8f ? GR_RGB(0xE8C547) : GR_C_OK; }

/* Every channel at a glance: a grid of small bars, as many to a row as fit */
static float draw_meters(GrUi* ui, float x, float y, float w, const float* m, uint32_t n) {
    GrCanvas* c = ui->canvas;
    const float cell = gr_px(ui, n > 256 ? 5.0f : n > 64 ? 7.0f : 10.0f), gap = gr_px(ui, 1.0f), hgt = gr_px(ui, n > 256 ? 10.0f : 14.0f);
    const int per = GR_MAX(1, (int)((w + gap) / (cell + gap)));
    const int rows = ((int)n + per - 1) / per;
    for (uint32_t i = 0; i < n; ++i) {
        const float cx = x + (float)(i % (uint32_t)per) * (cell + gap), cy = y + (float)(i / (uint32_t)per) * (hgt + gap * 2.0f);
        const GrRectF bg = { cx, cy, cell, hgt };
        if (!gr_canvas_visible(c, bg)) continue;
        gr_canvas_rect(c, bg, GR_C_TRACK, 0.0f);
        const float l = level(m[i]);
        if (l > 0.0f) gr_canvas_rect(c, (GrRectF){ cx, cy + hgt * (1.0f - l), cell, hgt * l }, level_color(l), 0.0f);
    }
    return (float)rows * (hgt + gap * 2.0f);
}

static float draw_editor(View* v, GrUi* ui, GrRectF E) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrBusConfig* cfg = &v->info.cfg;
    const float pad = gr_px(ui, GR_PAD), x = E.x + pad, w = E.w - pad * 2.0f - gr_px(ui, 6.0f);
    const float rh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 6.0f), cw = fminf(w * 0.6f, gr_px(ui, 220.0f));
    GrFont* hf = font(ui, 600, GR_SECTION_PX);
    GrFont* small = font(ui, 400, 10.5f);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (!hf || !small || !f) return 0.0f;
    float y = E.y - v->ed_scroll.pos + gap;
    wchar_t t[96];
    #define HEAD(s) do { gr_text(c, hf, x, roundf(y + gr_px(ui, 14.0f)), s, GR_C_TEXT_FAINT, 0.0f); y += gr_px(ui, 22.0f); } while (0)
    #define ROW(label) gr_field_row(ui, x, y, w, rh, label, cw)
    #define NEXT() (y += rh + gap)

    /* Name, and whether programs can find it */
    v->r_name = (GrRectF){ x, y, w, rh };
    gr_textbox(ui, p, HIT_ED_NAME, v->r_name, &v->name, L"Bus name", GR_ICON_BUS, v->naming && p->focused);
    NEXT();
    if (v->info.registered) {
        gr_draw_icon(ui, GR_ICON_CHECK, (GrRectF){ x, y, gr_px(ui, 14.0f), rh }, 12.0f, GR_C_OK);
        gr_text(c, small, x + gr_px(ui, 18.0f), roundf(y + rh * 0.5f + gr_font_cap(small) * 0.5f), L"Listed as an ASIO driver under this name", GR_C_TEXT_DIM, w);
    } else {
        const wchar_t* lb = gr_buses_registering() ? L"Waiting for Windows\x2026" : L"List as ASIO driver";
        const float bw = gr_button_width(ui, lb, GR_ICON_SHIELD);
        gr_button(ui, p, HIT_REGISTER, (GrRectF){ x, y, bw, rh }, lb, GR_ICON_SHIELD, true, !gr_buses_registering());
        gr_text(c, small, x + bw + gap, roundf(y + rh * 0.5f + gr_font_cap(small) * 0.5f), L"Not visible yet", GR_C_WARN, w - bw - gap);
    }
    NEXT();

    HEAD(L"CHANNELS");
    uint32_t val;
    val = v->dragging == HIT_IN ? v->drag_val : cfg->in_ch;
    step_text(HIT_IN, val, t, 96);
    gr_stepper(ui, p, HIT_IN, ROW(L"Inputs"), t, true); NEXT();
    val = v->dragging == HIT_OUT ? v->drag_val : cfg->out_ch;
    step_text(HIT_OUT, val, t, 96);
    gr_stepper(ui, p, HIT_OUT, ROW(L"Outputs"), t, true); NEXT();
    static const wchar_t* const names[] = { L"Numbers", L"Routing" };
    gr_segmented(ui, p, KIND_NAMES, ROW(L"Names"), names, 2, (int)cfg->names, true); NEXT();

    HEAD(L"PROGRAMS");
    static const wchar_t* const progs[] = { L"Shared", L"Exclusive" };
    const bool shared = cfg->max_clients > 1;
    gr_segmented(ui, p, KIND_PROGS, ROW(L"Programs"), progs, 2, shared ? 0 : 1, true); NEXT();
    if (shared) {
        val = v->dragging == HIT_MAXP ? v->drag_val : cfg->max_clients;
        step_text(HIT_MAXP, val, t, 96);
        gr_stepper(ui, p, HIT_MAXP, ROW(L"At most"), t, true); NEXT();
    }

    static const wchar_t* const access[] = { L"All", L"All but", L"Only" };
    gr_segmented(ui, p, KIND_ACCESS, ROW(L"Who"), access, 3, (int)cfg->access, true); NEXT();
    if (cfg->access != GR_BUS_ACCESS_ALL) {
        /* The programs named, as chips (a click takes one off), and a field to name another */
        float cx = x;
        for (uint32_t i = 0; i < cfg->app_count; ++i) {
            swprintf(t, 96, L"%ls  \x00D7", cfg->apps[i]);
            const float cw2 = fminf(gr_chip_width(ui, t, NULL), w);
            if (cx > x && cx + cw2 > x + w) { cx = x; y += rh + gap; }
            gr_chip(ui, p, gr_id(KIND_APP, i), (GrRectF){ cx, y, cw2, rh }, t, NULL, cfg->access == GR_BUS_ACCESS_ONLY);
            cx += cw2 + gap;
        }
        if (cfg->app_count) NEXT();
        if (cfg->app_count < GR_BUS_APPS) {
            v->r_app = (GrRectF){ x, y, w, rh };
            gr_textbox(ui, p, HIT_ED_APP, v->r_app, &v->app, L"Add a program: name.exe, Enter", GR_ICON_PLUS, v->adding && p->focused);
            NEXT();
        }
        gr_text(c, small, x, roundf(y + gr_px(ui, 8.0f)), cfg->access == GR_BUS_ACCESS_ONLY ? L"Only these may open it" : L"These may not open it", GR_C_TEXT_FAINT, w);
        y += gr_px(ui, 16.0f);
    }

    HEAD(L"FORMAT");
    static const wchar_t* const fmts[] = { L"Int32", L"Float", L"Int24" };
    gr_segmented(ui, p, KIND_FMT, ROW(L"Samples"), fmts, 3, (int)cfg->format, true); NEXT();
    static const wchar_t* const bufs[] = { L"Any", L"Fixed" };
    gr_segmented(ui, p, KIND_BUFMODE, ROW(L"Buffer"), bufs, 2, cfg->buffer ? 1 : 0, true); NEXT();
    if (cfg->buffer) {
        val = v->dragging == HIT_BUF ? v->drag_val : cfg->buffer;
        swprintf(t, 96, L"%u \x00B7 %.2f ms", val, val * 1000.0 / cfg->rate);
        gr_stepper(ui, p, HIT_BUF, ROW(L"Samples"), t, true); NEXT();
    }
    val = v->dragging == HIT_RATE ? v->drag_val : cfg->rate;
    step_text(HIT_RATE, val, t, 96);
    gr_stepper(ui, p, HIT_RATE, ROW(L"Bus rate"), t, true); NEXT();
    gr_switch_row(ui, p, HIT_CONVERT, (GrRectF){ x, y, w, rh }, L"Convert other rates", cfg->rate_policy == GR_BUS_RATE_ANY, true); NEXT();

    HEAD(L"TIMING");
    static const wchar_t* const timings[] = { L"Coordinated", L"Fastest", L"Delayed" };
    gr_segmented(ui, p, KIND_TIMING, (GrRectF){ x, y, w, rh }, timings, 3, (int)cfg->timing, true); NEXT();
    if (cfg->timing == GR_BUS_TIMING_DELAYED) {
        val = v->dragging == HIT_DELAY ? v->drag_val : cfg->delay_us / 1000u;
        step_text(HIT_DELAY, val, t, 96);
        gr_stepper(ui, p, HIT_DELAY, ROW(L"Held back"), t, true); NEXT();
    }
    static const wchar_t* const prios[] = { L"Max", L"High", L"Normal" };
    gr_segmented(ui, p, KIND_PRIO, ROW(L"Priority"), prios, 3, (int)cfg->priority, true); NEXT();
    const double ms = 1000.0 / cfg->rate;
    swprintf(t, 96, L"Margins %.2f ms in \x00B7 %.2f ms out%ls", v->info.send_margin * ms, v->info.ret_margin * ms, L"");
    if (v->info.delay) swprintf(t + wcslen(t), 96 - wcslen(t), L" \x00B7 %.1f ms held back", v->info.delay * ms);
    gr_text(c, small, x, roundf(y + gr_px(ui, 10.0f)), t, GR_C_TEXT_FAINT, w);
    y += gr_px(ui, 18.0f);

    HEAD(L"OPEN NOW");
    if (!v->nprogs) { gr_text(c, small, x, roundf(y + gr_px(ui, 10.0f)), L"No program has it open", GR_C_TEXT_FAINT, w); y += gr_px(ui, 20.0f); }
    for (int i = 0; i < v->nprogs; ++i) {
        const GrBusClientInfo* ci = &v->progs[i];
        const float mw = gr_px(ui, 40.0f);
        gr_text(c, f, x, roundf(y + gr_px(ui, 13.0f)), ci->exe, ci->running ? GR_C_TEXT : GR_C_TEXT_DIM, w - mw - gap);
        const GrRectF bar = { x + w - mw, y + gr_px(ui, 6.0f), mw, gr_px(ui, 5.0f) };
        gr_canvas_rect(c, bar, GR_C_TRACK, 0.0f);
        const float l = level(v->m_prog[i]);
        if (l > 0.0f) gr_canvas_rect(c, (GrRectF){ bar.x, bar.y, bar.w * l, bar.h }, level_color(l), 0.0f);
        if (ci->running)
            swprintf(t, 96, L"%.1f kHz \x00B7 %u \x00B7 %.2f ms in \x00B7 %.2f ms out \x00B7 %u dropout%ls", ci->rate / 1000.0, ci->buffer,
                     ci->lat_in_ms, ci->lat_out_ms, ci->dropouts, ci->dropouts == 1 ? L"" : L"s");
        else swprintf(t, 96, L"Open, not running");
        gr_text(c, small, x, roundf(y + gr_px(ui, 28.0f)), t, ci->dropouts ? GR_C_WARN : GR_C_TEXT_FAINT, w);
        y += gr_px(ui, 36.0f);
    }

    HEAD(L"LEVELS");
    gr_text(c, small, x, roundf(y + gr_px(ui, 9.0f)), L"Inputs", GR_C_TEXT_FAINT, w); y += gr_px(ui, 14.0f);
    y += draw_meters(ui, x, y, w, v->m_in, cfg->in_ch) + gap;
    gr_text(c, small, x, roundf(y + gr_px(ui, 9.0f)), L"Outputs", GR_C_TEXT_FAINT, w); y += gr_px(ui, 14.0f);
    y += draw_meters(ui, x, y, w, v->m_out, cfg->out_ch) + gap * 2.0f;

    const float bw = gr_button_width(ui, L"Remove bus", GR_ICON_CLOSE);
    gr_button(ui, p, HIT_REMOVE, (GrRectF){ x, y, bw, rh }, L"Remove bus", GR_ICON_CLOSE, false, true);
    y += rh + gap * 2.0f;
    #undef HEAD
    #undef ROW
    #undef NEXT
    return y - (E.y - v->ed_scroll.pos);
}

/* Meters and programs, read about 30 times a second while the editor shows */
static void on_meter(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (v->bus < 0 || !v->panel.shown) return;
    static float in[GR_BUS_CH_MAX], out[GR_BUS_CH_MAX];
    const int n = gr_bus_meters((uint32_t)v->bus, in, GR_BUS_CH_MAX, out, GR_BUS_CH_MAX);
    for (int i = 0; i < n; ++i) {
        v->m_in[i] = fmaxf(in[i], v->m_in[i] * 0.8f);
        v->m_out[i] = fmaxf(out[i], v->m_out[i] * 0.8f);
    }
    GrBusClientInfo now[GR_BUS_CLIENTS];
    const int got = gr_bus_clients((uint32_t)v->bus, now, GR_BUS_CLIENTS);   /* once: it reads and lowers the meters */
    const int np = GR_MIN(got, GR_BUS_CLIENTS);
    for (int i = 0; i < np; ++i) {
        const float prev = i < v->nprogs && v->progs[i].slot == now[i].slot ? v->m_prog[i] : 0.0f;
        v->m_prog[i] = fmaxf(now[i].peak, prev * 0.8f);
    }
    memcpy(v->progs, now, (size_t)np * sizeof now[0]);
    v->nprogs = np;
    gr_bus_get((uint32_t)v->bus, &v->info);
    gr_panel_damage(&v->panel, v->editor);
}

static void watch(View* v, bool on) {
    if (on == v->watching) return;
    v->watching = on;
    gr_buses_watch(on);
}

/* Wide enough for the bus editor beside the list (the list as wide as the panel's narrowest, up to 400 dip) */
#define SIDE_LIST_MIN 260.0f
#define SIDE_LIST_MAX 400.0f
#define SIDE_EDIT_MIN 340.0f

static void draw(GrPanel* p, GrUi* ui, GrRectF full) {
    View* v = view_of(p);
    build_rows(v);
    const bool beside = selected_bus(v) >= 0 && full.w >= gr_px(ui, SIDE_LIST_MIN + SIDE_EDIT_MIN);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    const float col = beside ? roundf(fminf(fmaxf(full.w * 0.4f, gr_px(ui, SIDE_LIST_MIN)), gr_px(ui, SIDE_LIST_MAX))) : full.w;
    const GrRectF body = { full.x, full.y, col, full.h };
    const float pad = gr_px(ui, GR_PAD), x = body.x + pad, w = body.w - pad * 2.0f;
    v->row_h = gr_px(ui, 38.0f);
    v->head_h = gr_px(ui, 30.0f);
    static const wchar_t* const tabs[TABS] = { L"ASIO", L"Audio", L"Video" };
    gr_tabs(ui, p, KIND_TAB, (GrRectF){ body.x, body.y, body.w, gr_px(ui, GR_TAB_H) }, tabs, TABS, v->tab);
    float y = body.y + gr_px(ui, GR_TAB_H) + gr_px(ui, 8.0f);
    const float bh = gr_px(ui, GR_CONTROL_H);
    if (v->tab == TAB_ASIO) {
        /* Greedy's buses are made here; the command lives with the bus manager */
        const int cmd = gr_cmd_find("asio.bus.add");
        const wchar_t* label = L"New bus";
        const float bw = gr_button_width(ui, label, GR_ICON_PLUS);
        v->r_search = (GrRectF){ x, y, w - bw - gr_px(ui, 6.0f), bh };
        gr_button(ui, p, HIT_NEW_BUS, (GrRectF){ x + w - bw, y, bw, bh }, label, GR_ICON_PLUS, true, cmd && gr_cmd_enabled(cmd));
    } else {
        v->r_search = (GrRectF){ x, y, w, bh };
    }
    gr_textbox(ui, p, HIT_SEARCH, v->r_search, &v->search, v->tab == TAB_VIDEO ? L"Search screens, windows, cameras" : L"Search devices", GR_ICON_SEARCH, v->typing && p->focused);
    y += bh + gr_px(ui, 6.0f);
    const float rest = fmaxf(0.0f, body.y + body.h - y);
    /* A Greedy bus selected: beside the list when there is room, otherwise under it (the list keeping what
       it needs, at most two fifths) */
    const int bus = selected_bus(v);
    if (bus != v->bus) {
        commit_name(v);
        v->bus = bus;
        v->ed_scroll.pos = 0.0f;
        v->dragging = 0;
        memset(v->m_in, 0, sizeof v->m_in);
        memset(v->m_out, 0, sizeof v->m_out);
        v->nprogs = 0;
        if (bus >= 0 && gr_bus_get((uint32_t)bus, &v->info)) gr_textbox_set(&v->name, v->info.cfg.name);
        else v->bus = -1;
    }
    watch(v, v->bus >= 0 && p->shown);
    if (v->bus >= 0) {
        if (beside) {
            v->list = (GrRectF){ body.x, y, body.w, rest };
            draw_rows(v, ui);
            gr_canvas_rect(ui->canvas, (GrRectF){ full.x + col, full.y, line, full.h }, GR_C_FIELD_LINE, 0.0f);
            v->editor = (GrRectF){ full.x + col + line, full.y, fmaxf(0.0f, full.w - col - line), full.h };
        } else {
            float content = 0.0f;
            for (size_t i = 0; i < v->rows.count; ++i) content += v->rows.items[i].item < 0 ? v->head_h : v->row_h;
            const float lh = fminf(content, roundf(rest * 0.4f));
            v->list = (GrRectF){ body.x, y, body.w, lh };
            draw_rows(v, ui);
            gr_canvas_rect(ui->canvas, (GrRectF){ body.x, y + lh, body.w, line }, GR_C_FIELD_LINE, 0.0f);
            v->editor = (GrRectF){ body.x, y + lh + line, body.w, fmaxf(0.0f, rest - lh - line) };
        }
        const GrRectI outer = gr_canvas_clip_push(ui->canvas, gr_recti_of(v->editor));
        v->ed_scroll.view = v->editor.h;
        v->ed_scroll.content = draw_editor(v, ui, v->editor);
        gr_scroll_clamp(&v->ed_scroll);
        gr_canvas_clip(ui->canvas, outer);
        gr_scroll_draw(ui, p, HIT_ED_SCROLL, &v->ed_scroll, v->editor);
    } else {
        v->editor = (GrRectF){ 0 };
        v->list = (GrRectF){ body.x, y, body.w, rest };
        draw_rows(v, ui);
    }
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void save(View* v) {
    gr_put_int("io.tab", v->tab);
    char key[48];
    for (int s = 0; s < SECTIONS; ++s) { snprintf(key, sizeof key, "io.folded.%d", kSections[s].id); gr_put_bool(key, v->folded[s]); }
    gr_event_post(GR_EV_LAYOUT, 0, 0, NULL);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)ctrl;
    View* v = view_of(p);
    const bool was = v->typing;
    v->typing = id == HIT_SEARCH;
    if (was != v->typing) gr_panel_damage(p, v->r_search);
    if (id != HIT_ED_NAME && v->naming) commit_name(v);
    if (id != HIT_ED_APP && v->adding) { v->adding = false; gr_panel_damage(p, v->r_app); }
    GrBusConfig cfg = v->info.cfg;
    switch (gr_id_kind(id)) {
        case KIND_PROGS:   cfg.max_clients = gr_id_index(id) == 1 ? 1 : GR_BUS_CLIENTS; apply(v, &cfg); gr_panel_damage_all(p); return;
        case KIND_FMT:     cfg.format = gr_id_index(id); apply(v, &cfg); return;
        case KIND_BUFMODE: cfg.buffer = gr_id_index(id) == 1 ? 256 : 0; apply(v, &cfg); gr_panel_damage_all(p); return;
        case KIND_NAMES:   cfg.names = gr_id_index(id); apply(v, &cfg); return;
        case KIND_TIMING:  cfg.timing = gr_id_index(id); if (cfg.timing == GR_BUS_TIMING_DELAYED && !cfg.delay_us) cfg.delay_us = 20000; apply(v, &cfg); gr_panel_damage_all(p); return;
        case KIND_PRIO:    cfg.priority = gr_id_index(id); apply(v, &cfg); return;
        case KIND_ACCESS:  cfg.access = gr_id_index(id); apply(v, &cfg); gr_panel_damage_all(p); return;
        case KIND_APP: {
            const uint32_t i = gr_id_index(id);
            if (i < cfg.app_count) {
                memmove(cfg.apps[i], cfg.apps[i + 1], (cfg.app_count - i - 1) * sizeof cfg.apps[0]);
                cfg.app_count--;
                memset(cfg.apps[cfg.app_count], 0, sizeof cfg.apps[0]);
                apply(v, &cfg);
                gr_panel_damage_all(p);
            }
            return;
        }
    }
    if (id >= HIT_IN && id <= HIT_DELAY + 2) {
        const uint32_t base = id - (id - HIT_IN) % 10, part = (id - HIT_IN) % 10;
        if (part == 0) { v->dragging = base; v->drag_x = x; v->drag_from = v->drag_val = step_value(&cfg, base); return; }
        if (part <= 2) {
            step_set(&cfg, base, step_next(base, step_value(&cfg, base), part == 2 ? 1 : -1));
            apply(v, &cfg);
            return;
        }
    }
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
                if (clicks == 2) {                         /* to the Preview */
                    GrPreviewSource s;
                    memset(&s, 0, sizeof s);
                    switch (it->kind) {
                        case GR_RES_DISPLAY:  s.kind = GR_PREVIEW_SCREEN; break;
                        case GR_RES_WINDOW:   s.kind = GR_PREVIEW_WINDOW; break;
                        case GR_RES_CAMERA:   s.kind = GR_PREVIEW_CAMERA; wcsncpy(s.path, it->key, MAX_PATH - 1); break;
                        case GR_RES_ASIO_BUS: s.kind = GR_PREVIEW_BUS; break;
                        case GR_RES_AUDIO_IN:
                        case GR_RES_AUDIO_OUT:
                        case GR_RES_AUDIO_LOOPBACK:
                        case GR_RES_APP_LOOPBACK:
                            s.kind = GR_PREVIEW_AUDIO;
                            wcsncpy(s.path, it->key, MAX_PATH - 1);
                            break;
                        default:              s.kind = GR_PREVIEW_OTHER; break;
                    }
                    s.res = it->id;
                    s.ext = s.kind == GR_PREVIEW_AUDIO ? (uint64_t)it->kind | (it->kind == GR_RES_APP_LOOPBACK ? it->ext << 32 : 0) : it->ext;
                    wcsncpy(s.name, it->name, 127);
                    wcsncpy(s.detail, it->detail, 127);
                    gr_preview_show(&s);
                }
            }
            gr_panel_damage(p, v->list);
            return;
        }
    }
    switch (id) {
        case HIT_SEARCH:  gr_textbox_click(&v->search, &p->ui, v->r_search, x, shift, clicks); gr_panel_damage(p, v->r_search); break;
        case HIT_SCROLL:  gr_scroll_press(&v->scroll, &p->ui, v->list, y); gr_panel_damage(p, v->list); break;
        case HIT_ED_SCROLL: gr_scroll_press(&v->ed_scroll, &p->ui, v->editor, y); gr_panel_damage(p, v->editor); break;
        case HIT_ED_NAME:
            v->naming = true;
            gr_textbox_click(&v->name, &p->ui, v->r_name, x, shift, clicks);
            gr_panel_damage(p, v->r_name);
            break;
        case HIT_ED_APP:
            v->adding = true;
            gr_textbox_click(&v->app, &p->ui, v->r_app, x, shift, clicks);
            gr_panel_damage(p, v->r_app);
            break;
        case HIT_CONVERT: cfg.rate_policy = cfg.rate_policy == GR_BUS_RATE_ANY ? GR_BUS_RATE_BUS : GR_BUS_RATE_ANY; apply(v, &cfg); break;
    }
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)x; (void)y;
    View* v = view_of(p);
    if (id == HIT_NEW_BUS && inside) {
        memset(v->had_bus, 0, sizeof v->had_bus);
        for (int i = 0; i < v->count[0]; ++i) if (v->items[0][i].ext < GR_BUS_MAX) v->had_bus[v->items[0][i].ext] = 1;
        v->select_new = true;
        gr_cmd_run_name("asio.bus.add", 0);
    }
    if (id == HIT_REGISTER && inside) { gr_cmd_run_name("asio.bus.register", 0); gr_panel_damage(p, v->editor); }
    if (id == HIT_REMOVE && inside && v->bus >= 0) { gr_cmd_run_name("asio.bus.remove", v->bus); v->bus = -1; v->sel = 0; gr_panel_damage_all(p); }
    if (v->dragging && id == v->dragging) {       /* scrubbed: applied once, on letting go (each change may reset programs) */
        GrBusConfig cfg = v->info.cfg;
        if (v->drag_val != v->drag_from) { step_set(&cfg, v->dragging, v->drag_val); apply(v, &cfg); }
        v->dragging = 0;
        gr_panel_damage(p, v->editor);
    }
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    if (id == HIT_SEARCH) { gr_textbox_drag(&v->search, &p->ui, v->r_search, x); gr_panel_damage(p, v->r_search); }
    else if (id == HIT_ED_NAME) { gr_textbox_drag(&v->name, &p->ui, v->r_name, x); gr_panel_damage(p, v->r_name); }
    else if (id == HIT_ED_APP) { gr_textbox_drag(&v->app, &p->ui, v->r_app, x); gr_panel_damage(p, v->r_app); }
    else if (id == HIT_SCROLL && gr_scroll_drag(&v->scroll, &p->ui, v->list, y)) gr_panel_damage(p, v->list);
    else if (id == HIT_ED_SCROLL && gr_scroll_drag(&v->ed_scroll, &p->ui, v->editor, y)) gr_panel_damage(p, v->editor);
    else if (v->dragging && id == v->dragging) {
        /* Scrubbing: doubles every 60 pixels for counts, one step per 24 pixels through lists */
        const float d = (x - v->drag_x) / gr_px(&p->ui, 1.0f);
        uint32_t nv = v->drag_from;
        if (id == HIT_BUF || id == HIT_RATE) { const int steps = (int)(d / 24.0f); for (int i = 0; i < abs(steps); ++i) nv = step_next(id, nv, steps > 0 ? 1 : -1); }
        else nv = (uint32_t)fmax(0.0, round((double)GR_MAX(v->drag_from, 1u) * pow(2.0, d / 60.0)) - (v->drag_from ? 0.0 : 1.0));
        GrBusConfig tmp = v->info.cfg;
        step_set(&tmp, id, nv);
        nv = step_value(&tmp, id);
        if (nv != v->drag_val) { v->drag_val = nv; gr_panel_damage(p, v->editor); }
    }
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    View* v = view_of(p);
    if (v->bus >= 0 && gr_rectf_has(v->editor, x, y)) {
        /* On a stepper the wheel steps it; elsewhere it scrolls */
        const uint32_t hit = gr_hit_at(p, x, y, NULL);
        if (hit >= HIT_IN && hit <= HIT_DELAY + 2) {
            const uint32_t base = hit - (hit - HIT_IN) % 10;
            GrBusConfig cfg = v->info.cfg;
            step_set(&cfg, base, step_next(base, step_value(&cfg, base), dy < 0 ? 1 : -1));
            apply(v, &cfg);
            return true;
        }
        if (gr_scroll_by(&v->ed_scroll, dy)) gr_panel_damage(p, v->editor);
        return true;
    }
    if (!gr_rectf_has(v->list, x, y)) return false;
    if (gr_scroll_by(&v->scroll, dy)) gr_panel_damage(p, v->list);
    return true;
}

static void searched(View* v) { v->rows_dirty = true; v->scroll.pos = 0.0f; gr_panel_damage_all(&v->panel); }

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    View* v = view_of(p);
    if (ctrl && vk == 'F') { v->typing = true; gr_panel_damage(p, v->r_search); return true; }
    if (ctrl && vk == VK_TAB) { v->tab = (v->tab + (shift ? TABS - 1 : 1)) % TABS; v->rows_dirty = true; save(v); gr_panel_damage_all(p); return true; }
    if (v->adding) {
        if (vk == VK_RETURN && v->app.len) {
            GrBusConfig cfg = v->info.cfg;
            wchar_t n[48];
            lstrcpynW(n, v->app.text, 44);
            if (!wcschr(n, L'.')) wcscat(n, L".exe");          /* "reaper" means reaper.exe */
            bool have = false;
            for (uint32_t i = 0; i < cfg.app_count; ++i) have |= lstrcmpiW(cfg.apps[i], n) == 0;
            if (!have && cfg.app_count < GR_BUS_APPS) { lstrcpynW(cfg.apps[cfg.app_count++], n, 48); apply(v, &cfg); }
            gr_textbox_set(&v->app, L"");
            gr_panel_damage_all(p);
            return true;
        }
        if (vk == VK_ESCAPE) { v->adding = false; gr_textbox_set(&v->app, L""); gr_panel_damage(p, v->editor); return true; }
        bool moved = false;
        if (gr_textbox_key(&v->app, vk, ctrl, shift, &moved) || moved) { gr_panel_damage(p, v->r_app); return true; }
        return vk != VK_TAB;
    }
    if (v->naming) {
        if (vk == VK_RETURN) { commit_name(v); gr_panel_damage(p, v->editor); return true; }
        if (vk == VK_ESCAPE) { v->naming = false; gr_textbox_set(&v->name, v->info.cfg.name); gr_panel_damage(p, v->editor); return true; }
        bool moved = false;
        if (gr_textbox_key(&v->name, vk, ctrl, shift, &moved) || moved) { gr_panel_damage(p, v->r_name); return true; }
        return vk != VK_TAB;
    }
    if (v->typing) {
        if (vk == VK_ESCAPE) { if (v->search.len) { gr_textbox_set(&v->search, L""); searched(v); } else { v->typing = false; gr_panel_damage_all(p); } return true; }
        bool moved = false;
        if (gr_textbox_key(&v->search, vk, ctrl, shift, &moved)) { searched(v); return true; }
        if (moved) { gr_panel_damage(p, v->r_search); return true; }
        return vk != VK_TAB;
    }
    if (vk == VK_F5) { gr_devices_refresh(GR_DEV_ALL); return true; }
    if (vk != VK_UP && vk != VK_DOWN) return false;
    build_rows(v);
    int at = -1;
    for (size_t i = 0; i < v->rows.count; ++i)
        if (v->rows.items[i].item >= 0 && v->items[v->rows.items[i].section][v->rows.items[i].item].id == v->sel) at = (int)i;
    for (int i = at + (vk == VK_DOWN ? 1 : -1); i >= 0 && i < (int)v->rows.count; i += vk == VK_DOWN ? 1 : -1)
        if (v->rows.items[i].item >= 0) { v->sel = v->items[v->rows.items[i].section][v->rows.items[i].item].id; break; }
    gr_panel_damage(p, v->list);
    return true;
}

static bool chr(GrPanel* p, wchar_t c) {
    View* v = view_of(p);
    if (v->naming) { if (gr_textbox_char(&v->name, c)) gr_panel_damage(p, v->r_name); return c >= 32; }
    if (v->adding) { if (c != L'\\' && c != L'/' && gr_textbox_char(&v->app, c)) gr_panel_damage(p, v->r_app); return c >= 32; }
    if (!v->typing) { if (c < 32) return false; v->typing = true; }
    if (gr_textbox_char(&v->search, c)) { searched(v); return true; }
    return c >= 32;
}

static void visible(GrPanel* p, bool on) { View* v = view_of(p); watch(v, on && v->bus >= 0); }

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
    v->sub_meter = gr_event_subscribe(gr_buses_topic(), on_meter, v);
    v->bus = -1;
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
    p->visible = visible;
    return p;
}

void gr_io_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    gr_event_unsubscribe(v->sub_res);
    gr_event_unsubscribe(v->sub_cmd);
    gr_event_unsubscribe(v->sub_meter);
    watch(v, false);
    for (int s = 0; s < SECTIONS; ++s) free(v->items[s]);
    gr_vec_free(&v->rows);
    gr_panel_free(p);
    free(v);
}
