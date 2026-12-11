#include "ui/gr_props_panel.h"
#include "asio/gr_buses.h"
#include "base/gr_cmd.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_fexist.h"
#include "base/gr_res.h"
#include "base/gr_select.h"
#include "base/gr_settings.h"
#include "scene/gr_animate.h"
#include "scene/gr_names.h"
#include "scene/gr_paint.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_SCROLL = 1, HIT_NAME, HIT_REMOVE, HIT_REGISTER, HIT_CONVERT, HIT_APP,
       HIT_OARGS, HIT_ORUN, HIT_OADD_FIELD, HIT_OADD_PARAM, HIT_OADD_STEP,
       HIT_IN = 100, HIT_OUT = 110, HIT_MAXP = 120, HIT_BUF = 130, HIT_RATE = 140, HIT_DELAY = 150 };   /* steppers: id, id+1 (-), id+2 (+) */
enum { KIND_FOLD = 1, KIND_PROGS, KIND_FMT, KIND_BUFMODE, KIND_NAMES, KIND_TIMING, KIND_PRIO, KIND_ACCESS, KIND_APP,
       KIND_OBJ0, KIND_OBJ1, KIND_OFIELD, KIND_OPARAM, KIND_OSTEP, KIND_ODEL,
       KIND_OPAINT0, KIND_OPAINT1, KIND_OGRAD0, KIND_OGRAD1, KIND_OGBAR, KIND_OSTOPH, KIND_PICK, KIND_PICKREC, KIND_OLPARAM,
       KIND_OBIND, KIND_OLABEL, KIND_OCORNERS, KIND_OSTOPACT,
       KIND_OTIP = 48, KIND_OPOP, KIND_OSEG = 64 /* + the segmented control's number this frame (Props.segs) */ };
#define SEG_MAX (256 - KIND_OSEG)
enum { ED_PROP, ED_FIELD, ED_NEW_FIELD, ED_PARAM, ED_NEW_PARAM, ED_STEP, ED_NEW_STEP, ED_ARGS,
       ED_PICK, ED_LPARAM, ED_NEW_LPARAM, ED_BIND, ED_NEW_BIND, ED_CORNERS };   /* what the text box edits */
enum { PS_BUS, PS_CHANNELS, PS_ACCESS, PS_FORMAT, PS_TIMING, PS_PROGRAMS, PS_LEVELS, PS_TRANSPORT, PS_DETAILS, PS_FILE,
       PS_LAYER, PS_SOURCE, PS_SCENE, PS_BANK, PS_TASK, PS_FIELDS, PS_PARAMS, PS_STEPS, PS_RUN,
       PS_SHAPE, PS_FILL, PS_STROKE, PS_TEXT, PS_EFFECTS, PS_LPARAMS, PS_BINDS, PS_PICTURE, PS_SOUND, PS_COUNT };
static const char* const kSecKey[PS_COUNT] = { "bus", "channels", "access", "format", "timing", "programs", "levels", "transport", "details", "file",
                                                 "layer", "source", "scene", "bank", "task", "fields", "params", "steps", "run",
                                                 "shape", "fill", "stroke", "text", "effects", "lparams", "binds", "picture", "sound" };
static const wchar_t* const kSecTitle[PS_COUNT] = { L"BUS", L"CHANNELS", L"ACCESS", L"FORMAT", L"TIMING AND LATENCY", L"OPEN NOW",
                                                L"LEVELS", L"TRANSPORT", L"DETAILS", L"FILE",
                                                L"LAYER", L"SOURCE", L"SCENE", L"BANK", L"TASK", L"TITLE FIELDS", L"PARAMETERS", L"STEPS", L"RUN",
                                                L"SHAPE", L"FILL", L"STROKE", L"TEXT", L"EFFECTS", L"PARAMETERS", L"BOUND PROPERTIES",
                                                L"PICTURE", L"SOUND" };

typedef struct Props {
    GrPanel    panel;
    uint32_t   seq;                                    /* the selection shown */
    GrSelection sel;
    GrResInfo  res;
    bool       have_res;
    /* a Greedy bus */
    int        bus;                                    /* -1: none */
    GrBusInfo  info;
    GrTextBox  name, app;
    bool       naming, adding;
    GrRectF    r_name, r_app, view;
    GrScroll   scroll;
    uint32_t   dragging;                               /* a stepper's value being scrubbed */
    float      drag_x;
    uint32_t   drag_from, drag_val;
    float      m_in[GR_BUS_CH_MAX], m_out[GR_BUS_CH_MAX];   /* shown levels, falling back slowly */
    float      m_prog[GR_BUS_CLIENTS];
    GrBusClientInfo progs[GR_BUS_CLIENTS];
    int        nprogs;
    bool       watching;
    GrBusLoad  load;                                   /* the service's, over the last second */
    int        ticks;
    /* a file */
    WIN32_FILE_ATTRIBUTE_DATA fa;
    bool       have_file;
    bool       folded[PS_COUNT];
    int        sub_sel, sub_res, sub_meter, sub_studio, sub_files;
    /* an object of the production */
    GrTextBox  ed;                                     /* the one text being typed */
    int        ed_kind;                                /* ED_*, -1: none */
    uint32_t   ed_id;
    GrRectF    r_ed;
    uint32_t   odrag;                                  /* a number being scrubbed */
    float      odrag_x;
    double     odrag_from;
    bool       odrag_moved;
    wchar_t    args[192];                              /* a task's arguments for Run */
    wchar_t    num[8];
    GrPopup    pop;                                    /* a property's choices */
    uint32_t   pop_id, pop_obj;                        /* which property's control opened it, of what */
    struct { uint32_t id; const wchar_t* const* labels; } drops[32];   /* the ones drawn with names of their own */
    int        ndrops;
    /* design elements */
    uint16_t   segs[SEG_MAX];                          /* each segmented control this frame: slot << 12 | property */
    int        nsegs;
    int        pick_slot, pick_prop;                   /* the colour being picked (-1: none) */
    float      pick_h, pick_s, pick_v;                 /* in HSV, so a grey keeps its hue */
    GrColor    pick_was;                               /* the colour they were worked out from */
    int        pick_drag;                              /* 0 none, 1 the square, 2 hue, 3 opacity */
    GrRectF    r_pick[3];
    GrColor    recent[12];                             /* colours picked lately */
    int        nrecent;
    int        stop_sel[2];                            /* the stop selected in the fill's and the stroke's gradient */
    int        stop_drag;                              /* paint << 8 | stop, +1; 0: none */
    bool       stop_off;                               /* dragged off the bar: let go, it goes */
    GrRectF    r_gbar[2];
} Props;

static Props* props_of(GrPanel* p) { return (Props*)p->ctx; }
static void obj_commit(Props* v);
static void pick_close(Props* v);
static bool design_commit(Props* v, int kind, uint32_t id, const wchar_t* t);
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }

/* ---- The bus's settings, as steppers take them ---------------------------------------------------- */

static const uint32_t kRates[] = { 44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000 };
#define RATES ((int)GR_COUNT(kRates))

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
    if (id == HIT_BUF) { uint32_t p = 16; while (p < v) p <<= 1; if (dir > 0) return p == v ? p << 1 : p; return p >> 1; }
    if (id == HIT_RATE) {
        int at = 0;
        for (int i = 0; i < RATES; ++i) if (kRates[i] <= v) at = i;
        return kRates[GR_CLAMP(at + dir, 0, RATES - 1)];
    }
    return dir > 0 ? v + 1 : (v ? v - 1 : 0);
}
static void step_text(uint32_t id, uint32_t v, wchar_t* out, int cap) {
    if (id == HIT_RATE) swprintf(out, cap, v % 1000 ? L"%.1f kHz" : L"%.0f kHz", v / 1000.0);
    else if (id == HIT_DELAY) swprintf(out, cap, L"%u ms", v);
    else swprintf(out, cap, L"%u", v);
}
static bool is_stepper(uint32_t id) { return id >= HIT_IN && id <= HIT_DELAY + 2; }

static void apply(Props* v, const GrBusConfig* c) {
    if (v->bus < 0) return;
    gr_bus_set((uint32_t)v->bus, c);
    gr_bus_get((uint32_t)v->bus, &v->info);
    gr_panel_damage(&v->panel, v->view);
}

static void commit_name(Props* v) {
    if (!v->naming) return;
    v->naming = false;
    if (v->bus < 0 || !v->name.len) return;
    GrBusConfig c = v->info.cfg;
    lstrcpynW(c.name, v->name.text, 32);
    apply(v, &c);
}

static void watch(Props* v, bool on) {
    if (on == v->watching) return;
    v->watching = on;
    gr_buses_watch(on);
}

/* ---- What is selected ---------------------------------------------------------------------------- */

static void resolve(Props* v) {
    const GrSelection s = gr_selection();
    const bool fresh = s.seq != v->seq;
    if (fresh) {
        gr_popup_close(&v->pop);
        commit_name(v);
        if (v->ed_kind >= 0) obj_commit(v);
        v->odrag = 0;
        v->adding = false;
        pick_close(v);
        v->stop_drag = 0;
        v->stop_sel[0] = v->stop_sel[1] = 0;
        v->seq = s.seq;
        v->sel = s;
        v->scroll.pos = 0.0f;
        v->dragging = 0;
        memset(v->m_in, 0, sizeof v->m_in);
        memset(v->m_out, 0, sizeof v->m_out);
        v->nprogs = 0;
    }
    /* A file's size and dates as last found by the presence thread (the disk may be a slow network or synced drive) */
    v->have_file = v->sel.kind == GR_SEL_FILE && gr_fexist_attr(v->sel.path, fresh ? 0 : 3000, &v->fa) == GR_FEXIST_YES;
    /* the resource is read every time: it changes under us (a bus renamed, a device gone) */
    v->have_res = v->sel.kind == GR_SEL_RESOURCE && gr_res_get(v->sel.res, &v->res) && v->res.present;
    const int bus = v->have_res && v->res.kind == GR_RES_ASIO_BUS ? (int)v->res.ext : -1;
    if (bus != v->bus || fresh) {
        if (bus != v->bus) commit_name(v);
        v->bus = bus >= 0 && gr_bus_get((uint32_t)bus, &v->info) ? bus : -1;
        if (v->bus >= 0 && !v->naming) gr_textbox_set(&v->name, v->info.cfg.name);
    }
    watch(v, v->bus >= 0 && v->panel.shown);
}

/* ---- Drawing helpers ------------------------------------------------------------------------------ */

/* A section's header: a click folds it. Returns whether it is open. */
static bool section(Props* v, GrUi* ui, float x0, float w0, float* y, int sec) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const float h = gr_px(ui, 28.0f), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    const GrRectF r = { x0, *y, w0, h };
    const uint32_t id = gr_id(KIND_FOLD, (uint32_t)sec);
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
    if (gr_canvas_visible(c, r)) {
        gr_canvas_rect(c, (GrRectF){ x0, *y, w0, line }, GR_C_LINE, 0.0f);
        if (p->hot == id) gr_canvas_rect(c, (GrRectF){ x0, *y + line, w0, h - line }, GR_C_HOVER, 0.0f);
        GrFont* hf = font(ui, 600, GR_SECTION_PX);
        const float pad = gr_px(ui, GR_PAD), base = roundf(*y + h * 0.5f + (hf ? gr_font_cap(hf) * 0.5f : 0.0f));
        gr_draw_icon(ui, v->folded[sec] ? GR_ICON_CHEVRON_RIGHT : GR_ICON_CHEVRON_DOWN,
                     (GrRectF){ x0 + pad - gr_px(ui, 4.0f), *y + (h - gr_px(ui, 12.0f)) * 0.5f, gr_px(ui, 12.0f), gr_px(ui, 12.0f) }, 10.0f, GR_C_TEXT_FAINT);
        if (hf) gr_text(c, hf, x0 + pad + gr_px(ui, 12.0f), base, kSecTitle[sec], p->hot == id ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT, 0.0f);
    }
    *y += h + (v->folded[sec] ? 0.0f : gr_px(ui, 4.0f));
    return !v->folded[sec];
}

/* A readout: what it is at the left, its value at the right */
static void kv(GrUi* ui, float x, float* y, float w, const wchar_t* k, const wchar_t* val, GrColor vc) {
    GrCanvas* c = ui->canvas;
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (!f) return;
    const float h = gr_px(ui, 20.0f), base = roundf(*y + h * 0.5f + gr_font_cap(f) * 0.5f);
    if (gr_canvas_visible(c, (GrRectF){ x, *y, w, h })) {
        const float kw = fminf(gr_font_width(f, k, -1), w * 0.45f);
        gr_text(c, f, x, base, k, GR_C_TEXT_FAINT, w * 0.45f);
        const float vw = gr_font_width(f, val, -1), room = w - kw - gr_px(ui, 10.0f);
        gr_text(c, f, vw <= room ? x + w - vw : x + kw + gr_px(ui, 10.0f), base, val, vc, room);
    }
    *y += h;
}

static void note(GrUi* ui, float x, float* y, float w, const wchar_t* s, GrColor col) {
    GrFont* small = font(ui, 400, 10.5f);
    if (small) gr_text(ui->canvas, small, x, roundf(*y + gr_px(ui, 12.0f)), s, col, w);
    *y += gr_px(ui, 18.0f);
}

/* A note over as many lines as it needs, broken between words */
static void note_wrap(GrUi* ui, float x, float* y, float w, const wchar_t* s, GrColor col) {
    GrFont* small = font(ui, 400, 10.5f);
    if (!small) return;
    wchar_t line[256];
    while (*s) {
        int n = (int)wcslen(s), fit = n, last = -1;
        for (int k = 1; k <= n && k < 255; ++k) {
            if (s[k] == L' ' || s[k] == 0) { if (gr_font_width(small, s, k) <= w) last = k; else break; }
        }
        if (gr_font_width(small, s, n) <= w && n < 255) fit = n;
        else fit = last > 0 ? last : GR_MIN(n, 254);
        wcsncpy(line, s, (size_t)fit);
        line[fit] = 0;
        gr_text(ui->canvas, small, x, roundf(*y + gr_px(ui, 12.0f)), line, col, w);
        *y += gr_px(ui, 15.0f);
        s += fit;
        while (*s == L' ') s++;
    }
    *y += gr_px(ui, 3.0f);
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

static GrIconId kind_icon(GrResKind k) {
    switch (k) {
        case GR_RES_AUDIO_IN: return GR_ICON_MIC;
        case GR_RES_AUDIO_OUT: return GR_ICON_SPEAKER;
        case GR_RES_AUDIO_LOOPBACK: case GR_RES_APP_LOOPBACK: return GR_ICON_LOOPBACK;
        case GR_RES_ASIO: case GR_RES_ASIO_BUS: return GR_ICON_BUS;
        case GR_RES_DISPLAY: return GR_ICON_MONITOR;
        case GR_RES_WINDOW: return GR_ICON_WINDOW;
        case GR_RES_CAMERA: return GR_ICON_CAMERA;
        default: return GR_ICON_FILE;
    }
}
static const wchar_t* kind_name(GrResKind k) {
    switch (k) {
        case GR_RES_AUDIO_IN: return L"Audio input";
        case GR_RES_AUDIO_OUT: return L"Audio output";
        case GR_RES_AUDIO_LOOPBACK: return L"System loopback";
        case GR_RES_APP_LOOPBACK: return L"Application loopback";
        case GR_RES_ASIO: return L"ASIO driver";
        case GR_RES_ASIO_BUS: return L"Greedy bus";
        case GR_RES_DISPLAY: return L"Screen";
        case GR_RES_WINDOW: return L"Window";
        case GR_RES_CAMERA: return L"Camera";
        case GR_RES_GPU: return L"Graphics card";
        default: return L"Resource";
    }
}

/* ---- A Greedy bus -------------------------------------------------------------------------------- */

static float draw_bus(Props* v, GrUi* ui, GrRectF E) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrBusConfig* cfg = &v->info.cfg;
    const float pad = gr_px(ui, GR_PAD), x = E.x + pad, w = E.w - pad * 2.0f - gr_px(ui, 6.0f);
    const float rh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 6.0f), cw = fminf(w * 0.68f, gr_px(ui, 240.0f));   /* three choices fit at the narrowest */
    GrFont* small = font(ui, 400, 10.5f);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (!small || !f) return 0.0f;
    const float top = E.y - v->scroll.pos;
    float y = top;
    wchar_t t[128];
    uint32_t val;
    const double ms = 1000.0 / cfg->rate;
    #define ROW(label) gr_field_row(ui, x, y, w, rh, label, cw)
    #define NEXT() (y += rh + gap)
    #define STEPPER(id, label, now) do { val = v->dragging == (id) ? v->drag_val : (now); step_text((id), val, t, 128); \
                                         gr_stepper(ui, p, (id), ROW(label), t, true); NEXT(); } while (0)

    if (section(v, ui, E.x, E.w, &y, PS_BUS)) {
        v->r_name = (GrRectF){ x, y, w, rh };
        gr_textbox(ui, p, HIT_NAME, v->r_name, &v->name, L"Bus name", GR_ICON_BUS, v->naming && p->focused);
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
    }

    if (section(v, ui, E.x, E.w, &y, PS_CHANNELS)) {
        STEPPER(HIT_IN, L"Inputs", cfg->in_ch);
        STEPPER(HIT_OUT, L"Outputs", cfg->out_ch);
        static const wchar_t* const names[] = { L"Numbers", L"Routing" };
        gr_segmented(ui, p, KIND_NAMES, ROW(L"Names"), names, 2, (int)cfg->names, true); NEXT();
    }

    if (section(v, ui, E.x, E.w, &y, PS_ACCESS)) {
        static const wchar_t* const progs[] = { L"Shared", L"Exclusive" };
        const bool shared = cfg->max_clients > 1;
        gr_segmented(ui, p, KIND_PROGS, ROW(L"Programs"), progs, 2, shared ? 0 : 1, true); NEXT();
        if (shared) STEPPER(HIT_MAXP, L"At most", cfg->max_clients);
        static const wchar_t* const access[] = { L"All", L"All but", L"Only" };
        gr_segmented(ui, p, KIND_ACCESS, ROW(L"Who"), access, 3, (int)cfg->access, true); NEXT();
        if (cfg->access != GR_BUS_ACCESS_ALL) {
            /* The programs named, as chips (a click takes one off), and a field to name another */
            float cx = x;
            for (uint32_t i = 0; i < cfg->app_count; ++i) {
                swprintf(t, 128, L"%ls  \x00D7", cfg->apps[i]);
                const float cw2 = fminf(gr_chip_width(ui, t, NULL), w);
                if (cx > x && cx + cw2 > x + w) { cx = x; y += rh + gap; }
                gr_chip(ui, p, gr_id(KIND_APP, i), (GrRectF){ cx, y, cw2, rh }, t, NULL, cfg->access == GR_BUS_ACCESS_ONLY);
                cx += cw2 + gap;
            }
            if (cfg->app_count) NEXT();
            if (cfg->app_count < GR_BUS_APPS) {
                v->r_app = (GrRectF){ x, y, w, rh };
                gr_textbox(ui, p, HIT_APP, v->r_app, &v->app, L"Add a program: name.exe, Enter", GR_ICON_PLUS, v->adding && p->focused);
                NEXT();
            }
            note(ui, x, &y, w, cfg->access == GR_BUS_ACCESS_ONLY ? L"Only these may open it" : L"These may not open it", GR_C_TEXT_FAINT);
        }
    }

    if (section(v, ui, E.x, E.w, &y, PS_FORMAT)) {
        static const wchar_t* const fmts[] = { L"Int32", L"Float", L"Int24" };
        gr_segmented(ui, p, KIND_FMT, ROW(L"Samples"), fmts, 3, (int)cfg->format, true); NEXT();
        static const wchar_t* const bufs[] = { L"Any", L"Fixed" };
        gr_segmented(ui, p, KIND_BUFMODE, ROW(L"Buffer"), bufs, 2, cfg->buffer ? 1 : 0, true); NEXT();
        if (cfg->buffer) {
            val = v->dragging == HIT_BUF ? v->drag_val : cfg->buffer;
            swprintf(t, 128, L"%u \x00B7 %.2f ms", val, val * ms);
            gr_stepper(ui, p, HIT_BUF, ROW(L"Samples"), t, true); NEXT();
        }
        STEPPER(HIT_RATE, L"Bus rate", cfg->rate);
        gr_switch_row(ui, p, HIT_CONVERT, (GrRectF){ x, y, w, rh }, L"Convert other rates", cfg->rate_policy == GR_BUS_RATE_ANY, true); NEXT();
    }

    if (section(v, ui, E.x, E.w, &y, PS_TIMING)) {
        static const wchar_t* const timings[] = { L"Coordinated", L"Fastest", L"Delayed" };
        gr_segmented(ui, p, KIND_TIMING, (GrRectF){ x, y, w, rh }, timings, 3, (int)cfg->timing, true); NEXT();
        if (cfg->timing == GR_BUS_TIMING_DELAYED) STEPPER(HIT_DELAY, L"Held back", cfg->delay_us / 1000u);
        static const wchar_t* const prios[] = { L"Max", L"High", L"Normal" };
        gr_segmented(ui, p, KIND_PRIO, ROW(L"Priority"), prios, 3, (int)cfg->priority, true); NEXT();
        /* What the timing makes: each part of a program's latency, and the round trip they add up to */
        const uint32_t buf = cfg->buffer ? cfg->buffer : 256;
        swprintf(t, 128, L"%.2f ms", v->info.send_margin * ms); kv(ui, x, &y, w, L"Send margin", t, GR_C_TEXT_DIM);
        swprintf(t, 128, L"%.2f ms", v->info.ret_margin * ms); kv(ui, x, &y, w, L"Return margin", t, GR_C_TEXT_DIM);
        if (v->info.delay) { swprintf(t, 128, L"%.2f ms each way", v->info.delay * ms); kv(ui, x, &y, w, L"Held back", t, GR_C_TEXT_DIM); }
        const double rt = (2.0 * buf + v->info.send_margin + v->info.ret_margin + 2.0 * v->info.delay) * ms;
        wchar_t k[48];
        swprintf(k, 48, L"Round trip at %u", buf);
        swprintf(t, 128, L"%.2f ms", rt);
        kv(ui, x, &y, w, k, t, GR_C_TEXT);
        note(ui, x, &y, w, L"Two buffers and both margins", GR_C_TEXT_FAINT);
    }

    if (section(v, ui, E.x, E.w, &y, PS_PROGRAMS)) {
        if (!v->nprogs) note(ui, x, &y, w, L"No program has it open", GR_C_TEXT_FAINT);
        for (int i = 0; i < v->nprogs; ++i) {
            const GrBusClientInfo* ci = &v->progs[i];
            const float mw = gr_px(ui, 40.0f);
            gr_text(c, f, x, roundf(y + gr_px(ui, 13.0f)), ci->exe, ci->running ? GR_C_TEXT : GR_C_TEXT_DIM, w - mw - gap);
            const GrRectF bar = { x + w - mw, y + gr_px(ui, 6.0f), mw, gr_px(ui, 5.0f) };
            gr_canvas_rect(c, bar, GR_C_TRACK, 0.0f);
            const float l = level(v->m_prog[i]);
            if (l > 0.0f) gr_canvas_rect(c, (GrRectF){ bar.x, bar.y, bar.w * l, bar.h }, level_color(l), 0.0f);
            if (ci->running)
                swprintf(t, 128, L"%.1f kHz \x00B7 %u \x00B7 %.2f ms in \x00B7 %.2f ms out \x00B7 %u dropout%ls", ci->rate / 1000.0, ci->buffer,
                         ci->lat_in_ms, ci->lat_out_ms, ci->dropouts, ci->dropouts == 1 ? L"" : L"s");
            else swprintf(t, 128, L"Open, not running");
            gr_text(c, small, x, roundf(y + gr_px(ui, 28.0f)), t, ci->dropouts ? GR_C_WARN : GR_C_TEXT_FAINT, w);
            y += gr_px(ui, 36.0f);
        }
    }

    if (section(v, ui, E.x, E.w, &y, PS_LEVELS)) {
        note(ui, x, &y, w, L"Inputs (what Greedy sends)", GR_C_TEXT_FAINT);
        y += draw_meters(ui, x, y, w, v->m_in, cfg->in_ch) + gap;
        note(ui, x, &y, w, L"Outputs (what programs play)", GR_C_TEXT_FAINT);
        y += draw_meters(ui, x, y, w, v->m_out, cfg->out_ch) + gap;
    }

    if (section(v, ui, E.x, E.w, &y, PS_TRANSPORT)) {
        /* The bus service, over the last second: its work per pass, and how late its passes come against
           what the margins hold */
        const GrBusLoad* L = &v->load;
        if (!L->passes) note(ui, x, &y, w, L"Measuring\x2026", GR_C_TEXT_FAINT);
        else {
            swprintf(t, 128, L"%.1f \x00B5s mean \x00B7 %.0f \x00B5s worst", L->pass_mean_us, L->pass_max_us);
            kv(ui, x, &y, w, L"Work per pass", t, GR_C_TEXT_DIM);
            swprintf(t, 128, L"%.1f%%", 100.0 * (double)L->late / (double)L->passes);
            kv(ui, x, &y, w, L"Passes late", t, L->late ? GR_C_TEXT_DIM : GR_C_OK);
            const double margin = (v->info.send_margin < v->info.ret_margin ? v->info.send_margin : v->info.ret_margin) * ms;
            swprintf(t, 128, L"%.2f ms of %.2f ms", L->gap_max_ms, margin);
            kv(ui, x, &y, w, L"Worst gap", t, L->gap_max_ms < margin * 0.8 ? GR_C_OK : GR_C_WARN);
            note(ui, x, &y, w, L->gap_max_ms < margin * 0.8 ? L"The margins hold the service's lateness" : L"Lateness near the margins: dropouts are possible",
                 L->gap_max_ms < margin * 0.8 ? GR_C_TEXT_FAINT : GR_C_WARN);
        }
        y += gap;
        const float bw = gr_button_width(ui, L"Remove bus", GR_ICON_CLOSE);
        gr_button(ui, p, HIT_REMOVE, (GrRectF){ x, y, bw, rh }, L"Remove bus", GR_ICON_CLOSE, false, true);
        y += rh + gap * 2.0f;
    }
    #undef ROW
    #undef NEXT
    #undef STEPPER
    return y - top;
}

/* ---- Any other resource, a file ------------------------------------------------------------------ */

static float draw_details(Props* v, GrUi* ui, GrRectF E) {
    const float pad = gr_px(ui, GR_PAD), x = E.x + pad, w = E.w - pad * 2.0f - gr_px(ui, 6.0f);
    const float top = E.y - v->scroll.pos;
    float y = top;
    wchar_t t[256];
    const GrResInfo* r = &v->res;
    if (section(v, ui, E.x, E.w, &y, PS_DETAILS)) {
        kv(ui, x, &y, w, L"Kind", kind_name(r->kind), GR_C_TEXT_DIM);
        if (r->detail[0]) kv(ui, x, &y, w, L"Detail", r->detail, GR_C_TEXT_DIM);
        if (r->in_ch || r->out_ch) {
            if (r->in_ch && r->out_ch) swprintf(t, 256, L"%u in \x00B7 %u out", r->in_ch, r->out_ch);
            else swprintf(t, 256, L"%u", r->in_ch ? r->in_ch : r->out_ch);
            kv(ui, x, &y, w, L"Channels", t, GR_C_TEXT_DIM);
        }
        if (r->rate) { swprintf(t, 256, r->rate % 1000 ? L"%.1f kHz" : L"%.0f kHz", r->rate / 1000.0); kv(ui, x, &y, w, L"Rate", t, GR_C_TEXT_DIM); }
        if (r->is_default) kv(ui, x, &y, w, L"System default", L"Yes", GR_C_ACCENT_HI);
        if (r->exclusive >= 0) {
            const GrCompInfo ci = gr_comp_info(r->exclusive);
            swprintf(t, 256, L"Exclusively, by %hs", ci.name);
            kv(ui, x, &y, w, L"In use", t, GR_C_WARN);
        } else if (r->users) {
            swprintf(t, 256, L"Shared, %u user%ls", r->users, r->users == 1 ? L"" : L"s");
            kv(ui, x, &y, w, L"In use", t, GR_C_TEXT_DIM);
        } else kv(ui, x, &y, w, L"In use", L"No", GR_C_TEXT_DIM);
        if (r->key[0]) kv(ui, x, &y, w, L"Identifier", r->key, GR_C_TEXT_FAINT);
        y += gr_px(ui, 8.0f);
    }
    return y - top;
}

static void size_text(uint64_t b, wchar_t* out, int cap) {
    if (b < 1024) swprintf(out, cap, L"%llu B", (unsigned long long)b);
    else if (b < (1ull << 20)) swprintf(out, cap, L"%.1f KB (%llu B)", b / 1024.0, (unsigned long long)b);
    else if (b < (1ull << 30)) swprintf(out, cap, L"%.1f MB (%llu B)", b / 1048576.0, (unsigned long long)b);
    else swprintf(out, cap, L"%.2f GB (%llu B)", b / 1073741824.0, (unsigned long long)b);
}
static void time_text(FILETIME ft, wchar_t* out, int cap) {
    FILETIME lt;
    SYSTEMTIME st;
    FileTimeToLocalFileTime(&ft, &lt);
    FileTimeToSystemTime(&lt, &st);
    swprintf(out, cap, L"%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

static float draw_file(Props* v, GrUi* ui, GrRectF E) {
    const float pad = gr_px(ui, GR_PAD), x = E.x + pad, w = E.w - pad * 2.0f - gr_px(ui, 6.0f);
    const float top = E.y - v->scroll.pos;
    float y = top;
    wchar_t t[MAX_PATH + 32];
    if (section(v, ui, E.x, E.w, &y, PS_FILE)) {
        const bool dir = v->fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        const wchar_t* slash = wcsrchr(v->sel.path, L'\\');
        const wchar_t* dot = dir ? NULL : wcsrchr(v->sel.path, L'.');
        if (dot && slash && dot < slash) dot = NULL;
        if (dir) kv(ui, x, &y, w, L"Kind", L"Folder", GR_C_TEXT_DIM);
        else { swprintf(t, MAX_PATH + 32, L"%ls file", dot ? dot + 1 : L"A"); kv(ui, x, &y, w, L"Kind", t, GR_C_TEXT_DIM); }
        if (slash) { wcsncpy(t, v->sel.path, (size_t)(slash - v->sel.path)); t[slash - v->sel.path] = 0; kv(ui, x, &y, w, L"Folder", t, GR_C_TEXT_DIM); }
        if (!dir) { size_text(((uint64_t)v->fa.nFileSizeHigh << 32) | v->fa.nFileSizeLow, t, MAX_PATH + 32); kv(ui, x, &y, w, L"Size", t, GR_C_TEXT_DIM); }
        time_text(v->fa.ftLastWriteTime, t, MAX_PATH + 32); kv(ui, x, &y, w, L"Modified", t, GR_C_TEXT_DIM);
        time_text(v->fa.ftCreationTime, t, MAX_PATH + 32); kv(ui, x, &y, w, L"Created", t, GR_C_TEXT_DIM);
        if (v->fa.dwFileAttributes & FILE_ATTRIBUTE_READONLY) kv(ui, x, &y, w, L"Read only", L"Yes", GR_C_WARN);
        note(ui, x, &y, w, L"Double-click it in the Media Browser to see it in the Preview", GR_C_TEXT_FAINT);
    }
    return y - top;
}

/* ---- An object of the production: every property of it, edited in place --------------------------- */

/* What is selected, now: slot 0 the object itself, slot 1 a layer's source. NULL if it is gone. */
static void* obj_at(Props* v, int slot, GrObjType* type) {
    GrProduction* P = gr_studio();
    const GrSelection* s = &v->sel;
    if (s->kind != GR_SEL_OBJECT) return NULL;
    if (s->obj_type == GR_OBJ_LAYER) {
        GrLayer* l = gr_layer_get(gr_scene_get(P, s->scene), s->obj, NULL);
        if (!l) return NULL;
        if (slot == 0) { *type = GR_OBJ_LAYER; return l; }
        *type = GR_OBJ_SOURCE;
        return gr_src_get(P, l->source);
    }
    if (slot) return NULL;
    *type = (GrObjType)s->obj_type;
    switch (s->obj_type) {
        case GR_OBJ_SOURCE: return gr_src_get(P, s->obj);
        case GR_OBJ_SCENE:  return gr_scene_get(P, s->obj);
        case GR_OBJ_BANK:   return gr_bank_get(P, s->obj);
        case GR_OBJ_TASK:   return gr_task_get(P, s->obj);
        default:            return NULL;
    }
}

/* Any object's name and id, whatever its type (they lead every type's struct) */
static const wchar_t* obj_name(GrObjType t, void* o) {
    switch (t) {
        case GR_OBJ_LAYER:  return ((GrLayer*)o)->name;
        case GR_OBJ_SOURCE: return ((GrSource*)o)->name;
        case GR_OBJ_SCENE:  return ((GrScene*)o)->name;
        case GR_OBJ_BANK:   return ((GrBank*)o)->name;
        case GR_OBJ_TASK:   return ((GrTask*)o)->name;
        default:            return L"";
    }
}

/* What a property is called in tasks: a layer by "Scene/Layer", the rest by name */
static void obj_target(Props* v, GrObjType t, void* o, wchar_t* out, int cap) {
    if (t == GR_OBJ_LAYER) gr_studio_layer_path(v->sel.scene, ((GrLayer*)o)->id, out, cap);
    else swprintf(out, (size_t)cap, L"%ls", obj_name(t, o));
}

/* An id shown as the name of what it points to */
static void id_text(uint32_t id, wchar_t* out, int cap) {
    GrProduction* P = gr_studio();
    const GrSource* s = gr_src_get(P, id);
    const GrScene* sc = s ? NULL : gr_scene_get(P, id);
    if (!id) swprintf(out, (size_t)cap, L"\x2014");
    else if (s) swprintf(out, (size_t)cap, L"%ls", s->name);
    else if (sc) swprintf(out, (size_t)cap, L"%ls", sc->name);
    else swprintf(out, (size_t)cap, L"#%u", id);
}

static bool numeric(const GrProp* pr) { return pr->type == GR_P_FLOAT || pr->type == GR_P_INT || pr->type == GR_P_TIME; }

/* How far one pixel of scrubbing moves it: a range's 400th, a pixel for positions, a step for counts */
static double scrub_step(const GrProp* pr) {
    if (pr->type == GR_P_INT) return pr->hi > pr->lo && pr->hi - pr->lo <= 64.0f ? 0.1 : 1.0;
    if (pr->hi > pr->lo) return fmax(0.001, (double)(pr->hi - pr->lo) / 400.0);
    return 1.0;
}

/* The property changed by the operator: told to a task being recorded, as the value it ended at */
static void recorded(Props* v, GrObjType t, void* o, const GrProp* pr) {
    if (!gr_studio_recording() || t == GR_OBJ_TASK) return;
    wchar_t target[160], val[200];
    obj_target(v, t, o, target, 160);
    gr_prop_get(o, pr, val, 200);
    gr_studio_record(GR_ACT_SET, target, pr->name, val);
}

static void obj_set_num(Props* v, int slot, int prop, double x) {
    GrObjType t;
    void* o = obj_at(v, slot, &t);
    int n = 0;
    const GrProp* props = o ? gr_props(t, &n) : NULL;
    if (!o || prop >= n) return;
    const GrProp* pr = &props[prop];
    if (pr->hi > pr->lo) x = GR_CLAMP(x, (double)pr->lo, (double)pr->hi);
    if (pr->type == GR_P_INT) x = round(x);
    if (gr_prop_num(o, pr) == x) return;
    gr_prop_set_num(gr_studio(), t, o, pr, x);
    recorded(v, t, o, pr);
}

static void obj_set_text(Props* v, int slot, int prop, const wchar_t* text) {
    GrObjType t;
    void* o = obj_at(v, slot, &t);
    int n = 0;
    const GrProp* props = o ? gr_props(t, &n) : NULL;
    if (!o || prop >= n) return;
    const GrProp* pr = &props[prop];
    GrProduction* P = gr_studio();
    if (!strcmp(pr->name, "name") && (t == GR_OBJ_SCENE || t == GR_OBJ_TASK)) {
        /* Scenes and tasks are called by their name: never none, nor another's */
        while (*text == L' ') text++;
        const GrScene* sc = t == GR_OBJ_SCENE ? gr_scene_find(P, text) : NULL;
        const GrTask* tk = t == GR_OBJ_TASK ? gr_task_find(P, text) : NULL;
        if (!*text) return;
        if ((sc && sc != o) || (tk && tk != o)) { swprintf(P->error, 160, L"There is another %ls called \x201C%.60ls\x201D: choose another name", sc ? L"scene" : L"task", text); return; }
    }
    if (pr->type == GR_P_ID) {
        /* A name: what it names, a source first */
        const GrSource* s = gr_src_find(P, text);
        const GrScene* sc = s ? NULL : gr_scene_find(P, text);
        wchar_t num[16];
        if (s || sc) { swprintf(num, 16, L"%u", s ? s->id : sc->id); text = num; }
        if (!gr_prop_set(P, t, o, pr, text)) swprintf(P->error, 160, L"No source or scene is called %ls", text);
    } else if (!gr_prop_set(P, t, o, pr, text)) {
        return;
    }
    if (pr->type == GR_P_ID || !strcmp(pr->name, "path") || !strcmp(pr->name, "key")) gr_prod_resolve(P);
    recorded(v, t, o, pr);
}

/* A row with its label; returns the rect for the control */
/* What a property is, shown when the pointer rests on its name */
static const wchar_t* prop_tip(const char* name) {
    static const struct { const char* name; const wchar_t* tip; } k[] = {
        { "x", L"X\nThe left edge, in the scene's pixels from its left" }, { "y", L"Y\nThe top edge, in the scene's pixels from its top" },
        { "w", L"Width\nIn the scene's pixels" }, { "h", L"Height\nIn the scene's pixels" },
        { "rot", L"Rotation\nIn degrees, clockwise, around the layer's centre" },
        { "id", L"Id\nA handle of its own for tasks: #score acts on it wherever it is and whatever it is called" },
        { "class", L"Classes\nHandles shared by several, with spaces between: a task on .sponsor acts on all that carry it" },
        { "crop_l", L"Crop left\nThe share of the picture cut from its left (0 to 1)" }, { "crop_t", L"Crop top\nThe share cut from its top" },
        { "crop_r", L"Crop right\nThe share cut from its right" }, { "crop_b", L"Crop bottom\nThe share cut from its bottom" },
        { "opacity", L"Opacity\n0 transparent, 1 solid. Tasks can move it over time to fade" },
        { "visible", L"Visible\nShown in the scene. Hidden layers keep their place and settings" },
        { "locked", L"Locked\nCan't be moved or resized on the stage by accident, nor rearranged by a layout" },
        { "blend", L"Blend\nHow the layer mixes with what is under it" },
        { "key", L"Key\nMakes a colour of the picture transparent (green or blue screen)" },
        { "key_color", L"Key colour\nThe colour made transparent" }, { "key_tol", L"Key tolerance\nHow far from the key colour still goes transparent" },
        { "gain_db", L"Gain\nThe sound's level in dB: 0 as it comes, \x2212" L"60 silent. Tasks can fade it" },
        { "mute", L"Mute\nThe sound off, its level kept" }, { "pan", L"Pan\n\x2212" L"1 left, 0 centre, 1 right" },
        { "delay_ms", L"Delay\nHolds the sound back this many milliseconds, to line it up with a later picture (lip sync)" },
        { "channels", L"Channels\nThe input channels taken" },
        { "sync", L"Sync\nWhat this source's timing follows" }, { "latency", L"Latency\nHow late it arrives, measured: used to line sources up" },
        { "fps", L"Frame rate\nPictures per second of the scene's output" }, { "rate", L"Rate\nSamples or frames per second" },
        { "sample_rate", L"Sample rate\nThe scene's sound: samples per second" },
        { "bg", L"Background\nThe colour behind every layer" },
        { "program", L"Live\nThe scene on air now: what the audience sees and hears" },
        { "preview", L"Next\nThe scene a task's Cut or Auto takes to air: it changes places with the live one" },
        { "trans", L"Transition\nHow Auto takes the next scene to air: cut, mix, dip through a colour, wipe or stinger" },
        { "trans_ms", L"Duration\nHow long Auto's transition takes, in milliseconds" },
        { "dip", L"Dip colour\nThe colour a dip transition passes through" },
        { "stinger", L"Stinger\nThe animation played over a stinger transition" },
        { "in_ms", L"In\nWhere playback starts in the file" }, { "out_ms", L"Out\nWhere playback ends in the file" },
        { "replay_of", L"Replays\nThe source this replay records continuously" }, { "replay_secs", L"Kept\nSeconds of that source kept ready to replay" },
        { "replay_speed", L"Speed\nReplay speed: 0.5 is half speed" }, { "play_mark", L"Playing mark\nWhich marked moment plays" },
        { "auto_spare", L"Auto spare\nSwitches to the spare by itself when this source fails" },
        { "using_spare", L"Using spare\nThe spare is on now in place of this source" },
        { "grade", L"Processing\nThe source's picture processing (curves, hue, levels): edited in Processors, from the layer's menu" },
        { "fourcc", L"Format\nThe pixel format the device delivers" },
        { "title", L"Graphic\nThe kind of graphic: lower third, score, clock\x2026" }, { "color", L"Colour" },
        { "source", L"Source\nWhat the layer shows: the same source can be in many layers and scenes" },
        { "scene", L"Scene\nThe scene nested in this source" }, { "path", L"File\nWhere it is on disk" },
    };
    for (size_t i = 0; i < GR_COUNT(k); ++i) if (!strcmp(k[i].name, name)) return k[i].tip;
    return NULL;
}

static GrRectF obj_row(GrUi* ui, float x, float y, float w, const wchar_t* label) {
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    const float h = gr_px(ui, GR_CONTROL_H), lw = fminf(w * 0.42f, gr_px(ui, 110.0f));
    if (f) gr_text(ui->canvas, f, x, roundf(y + h * 0.5f + gr_font_cap(f) * 0.5f), label, GR_C_TEXT_FAINT, lw - gr_px(ui, 6.0f));
    return (GrRectF){ x + lw, y, w - lw, h };
}

/* A field that shows a value and takes a click (text) or a drag (numbers) */
static void obj_field_c(Props* v, GrUi* ui, uint32_t id, GrRectF r, const wchar_t* text, bool scrub, GrColor swatch, GrColor tc) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    if (v->ed_kind >= 0 && v->ed_id == id) {
        v->r_ed = r;
        gr_textbox(ui, p, id, r, &v->ed, NULL, GR_ICON_COUNT, true);
        return;
    }
    const bool hot = p->hot == id, held = p->active == id;
    gr_canvas_frame(c, r, held ? GR_C_PRESS : hot ? GR_C_HOVER : GR_C_FIELD, gr_px(ui, 4.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_C_FIELD_LINE);
    float tx = r.x + gr_px(ui, 8.0f);
    if (swatch) {
        /* a colour with any opacity: over a checkerboard, so clear reads as clear */
        const float s = r.h - gr_px(ui, 10.0f), q = roundf(s * 0.5f);
        const GrRectF sw = { tx, r.y + gr_px(ui, 5.0f), s, s };
        gr_canvas_rect(c, sw, GR_RGB(0xCCCCCC), gr_px(ui, 3.0f));
        gr_canvas_rect(c, (GrRectF){ sw.x, sw.y, q, q }, GR_RGB(0x888888), 0.0f);
        gr_canvas_rect(c, (GrRectF){ sw.x + q, sw.y + q, s - q, s - q }, GR_RGB(0x888888), 0.0f);
        gr_canvas_frame(c, sw, swatch, gr_px(ui, 3.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_RGBA(0xFFFFFF, 0x30));
        tx += s + gr_px(ui, 6.0f);
    }
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (f) gr_text(c, f, tx, roundf(r.y + r.h * 0.5f + gr_font_cap(f) * 0.5f), text, tc, r.x + r.w - tx - gr_px(ui, 6.0f));
    if (scrub) {   /* the scrub marks: a value that can be dragged */
        const float mx = r.x + r.w - gr_px(ui, 8.0f), my = r.y + r.h * 0.5f;
        gr_canvas_rect(c, (GrRectF){ mx - gr_px(ui, 1.0f), my - gr_px(ui, 4.0f), gr_px(ui, 1.0f), gr_px(ui, 8.0f) }, GR_C_TEXT_FAINT, 0.0f);
        gr_canvas_rect(c, (GrRectF){ mx - gr_px(ui, 4.0f), my - gr_px(ui, 4.0f), gr_px(ui, 1.0f), gr_px(ui, 8.0f) }, GR_C_TEXT_FAINT, 0.0f);
    }
    gr_hit_add(p, id, r, scrub ? GR_CURSOR_SIZEWE : GR_CURSOR_IBEAM);
}
static void obj_field(Props* v, GrUi* ui, uint32_t id, GrRectF r, const wchar_t* text, bool scrub, GrColor swatch) {
    obj_field_c(v, ui, id, r, text, scrub, swatch, GR_C_TEXT);
}

static GrColor color_of(const void* o, const GrProp* pr) { return *(const uint32_t*)((const char*)o + pr->off); }
static float pick_draw(Props* v, GrUi* ui, float x, float y, float w, void* o, const GrProp* pr);

/* A segmented control's kind this frame, remembered so a press finds its property; 0 if there are too many */
static uint32_t seg_kind(Props* v, int slot, int prop) {
    if (v->nsegs >= SEG_MAX || prop >= 4096) return 0;
    v->segs[v->nsegs] = (uint16_t)(slot << 12 | prop);
    return (uint32_t)(KIND_OSEG + v->nsegs++);
}

/* The property's control in r, whatever its type */
static void prop_control(Props* v, GrUi* ui, int slot, int i, const GrProp* pr, void* o, GrRectF r, const wchar_t* const* labels) {
    GrPanel* p = &v->panel;
    const uint32_t id = gr_id(KIND_OBJ0 + (uint32_t)slot, (uint32_t)i);
    wchar_t text[200];
    /* bound to an expression: the expression shows, and a click edits it */
    const wchar_t* bound = slot == 0 && v->sel.obj_type == GR_OBJ_LAYER ? gr_layer_bound((const GrLayer*)o, pr->name) : NULL;
    if (bound && bound[0]) {
        swprintf(text, 200, L"\x0192  %ls", bound);
        obj_field_c(v, ui, id, r, text, false, 0, GR_C_ACCENT_HI);
        return;
    }
    switch (pr->type) {
        case GR_P_BOOL: {
            const bool on = gr_prop_num(o, pr) != 0.0;
            gr_switch_row(ui, p, id, r, on ? L"On" : L"Off", on, true);
            break;
        }
        case GR_P_ENUM: {
            const uint32_t k = pr->count <= 4 && r.w >= gr_px(ui, 46.0f) * (float)pr->count ? seg_kind(v, slot, i) : 0;
            if (k) {
                const wchar_t* names[4];
                wchar_t buf[4][24];
                for (int n = 0; n < pr->count; ++n) {
                    if (labels) names[n] = labels[n];
                    else { swprintf(buf[n], 24, L"%hs", pr->names[n]); buf[n][0] = (wchar_t)towupper(buf[n][0]); names[n] = buf[n]; }
                }
                gr_segmented(ui, p, k, r, names, pr->count, (int)gr_prop_num(o, pr), true);
            } else {
                /* Many choices: a click lists them, the wheel steps through them */
                const int e = (int)gr_prop_num(o, pr);
                if (labels && v->ndrops < (int)GR_COUNT(v->drops)) { v->drops[v->ndrops].id = id; v->drops[v->ndrops++].labels = labels; }
                if (labels) swprintf(text, 200, L"%ls", labels[GR_CLAMP(e, 0, pr->count - 1)]);
                else { gr_prop_get(o, pr, text, 200); text[0] = (wchar_t)towupper(text[0]); }
                obj_field(v, ui, id, (GrRectF){ r.x, r.y, r.w, r.h }, text, false, 0);
                const float is = gr_px(ui, 12.0f);
                gr_draw_icon(ui, GR_ICON_CHEVRON_DOWN, (GrRectF){ r.x + r.w - is - gr_px(ui, 8.0f), r.y + (r.h - is) * 0.5f, is, is }, 12.0f, GR_C_TEXT_DIM);
            }
            break;
        }
        case GR_P_COLOR: {
            const GrColor col = color_of(o, pr);
            gr_color_text(col, text, 200);
            obj_field(v, ui, id, r, text, false, col ? col : 0x01000000u);
            break;
        }
        case GR_P_ID:
            if (v->sel.obj_type == GR_OBJ_TASK && !(uint32_t)gr_prop_num(o, pr)) wcscpy(text, L"Any scene");
            else if (!strcmp(pr->name, "parent")) {
                const GrLayer* l = gr_layer_get(gr_scene_get(gr_studio(), v->sel.scene), (GrObjId)gr_prop_num(o, pr), NULL);
                wcscpy(text, l ? l->name : L"\x2014");
            } else id_text((uint32_t)gr_prop_num(o, pr), text, 200);
            obj_field(v, ui, id, r, text, false, 0);
            {
                const float is = gr_px(ui, 12.0f);
                gr_draw_icon(ui, GR_ICON_CHEVRON_DOWN, (GrRectF){ r.x + r.w - is - gr_px(ui, 8.0f), r.y + (r.h - is) * 0.5f, is, is }, 12.0f, GR_C_TEXT_DIM);
            }
            break;
        default: {
            gr_prop_get(o, pr, text, 200);
            const size_t nl = strlen(pr->name);
            if (pr->type == GR_P_TIME || (nl > 3 && !strcmp(pr->name + nl - 3, "_ms"))) wcscat(text, L" ms");
            else if (!strcmp(pr->name, "rot") || (nl > 6 && !strcmp(pr->name + nl - 6, ".angle"))) wcscat(text, L"\x00B0");
            else if (!strcmp(pr->name, "gain_db")) wcscat(text, L" dB");
            else if (!strcmp(pr->name, "opacity") || (nl > 8 && !strcmp(pr->name + nl - 8, ".opacity")) || (nl > 7 && !strcmp(pr->name + nl - 7, ".spread")) ||
                     (nl > 3 && !strcmp(pr->name + nl - 3, ".at"))) {
                swprintf(text, 200, L"%.0f%%", gr_prop_num(o, pr) * 100.0);
            }
            obj_field(v, ui, id, r, text, numeric(pr), 0);
            break;
        }
    }
}

/* The property's name at the left of its row: its tip, and for a layer's, a click binds it to an expression */
static GrRectF prop_label(Props* v, GrUi* ui, float x, float y, float w, int slot, int i, const GrProp* pr, const wchar_t* label) {
    GrPanel* p = &v->panel;
    const bool layer = slot == 0 && v->sel.obj_type == GR_OBJ_LAYER;
    const uint32_t lid = gr_id(KIND_OLABEL, (uint32_t)(slot << 16 | i));
    const float lw = fminf(w * 0.42f, gr_px(ui, 110.0f)), h = gr_px(ui, GR_CONTROL_H);
    if (layer && p->hot == lid) gr_canvas_rect(ui->canvas, (GrRectF){ x - gr_px(ui, 4.0f), y, lw, h }, GR_C_HOVER, gr_px(ui, 3.0f));
    const GrRectF r = obj_row(ui, x, y, w, label);
    gr_hit_add(p, lid, (GrRectF){ x, r.y, r.x - x, r.h }, layer ? GR_CURSOR_HAND : GR_CURSOR_ARROW);
    const wchar_t* tip = prop_tip(pr->name);
    if (v->sel.obj_type == GR_OBJ_TASK && !strcmp(pr->name, "scene")) tip = L"Scene\nThe scene this task is for: it is listed under it in Timeline, and its layers come first. Changing it points the steps at the layers of the same names there";
    if (v->sel.obj_type == GR_OBJ_TASK && !strcmp(pr->name, "loop")) tip = L"Loop\nStarts again at the end, until it is stopped";
    wchar_t buf[400];
    if (layer) {
        swprintf(buf, 400, L"%ls%ls%hs\nClick the name to bind it to an expression: {name}, {i * 120}, {team | home: #E33, away: #36F, else: #888}",
                 tip ? tip : label, tip ? L"" : L"\nProperty ", tip ? "" : pr->name);
        gr_hit_tip(p, buf);
    } else if (tip) gr_hit_tip(p, tip);
    return r;
}

static float obj_props(Props* v, GrUi* ui, float x, float y, float w, int slot, GrObjType t, void* o) {
    int n = 0;
    const GrProp* props = gr_props(t, &n);
    const float rh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 5.0f);
    for (int i = 0; i < n; ++i) {
        const GrProp* pr = &props[i];
        /* What does not apply to this one stays out of the way */
        if (t == GR_OBJ_SOURCE) {
            const GrSource* s = (const GrSource*)o;
            const bool dev = s->kind == GR_SRC_DEVICE, file = s->kind == GR_SRC_FILE;
            if ((!strcmp(pr->name, "key") || !strcmp(pr->name, "res_kind") || !strcmp(pr->name, "auto_spare") || !strcmp(pr->name, "using_spare")) && !dev) continue;
            if (!strcmp(pr->name, "path") && !file) continue;
            if (!strcmp(pr->name, "scene") && s->kind != GR_SRC_SCENE) continue;
            if (!strcmp(pr->name, "title") && s->kind != GR_SRC_TITLE) continue;
            if (!strcmp(pr->name, "color") && s->kind != GR_SRC_COLOR && s->kind != GR_SRC_TITLE) continue;
            if ((!strncmp(pr->name, "replay", 6) || !strcmp(pr->name, "play_mark")) && s->kind != GR_SRC_REPLAY) continue;
            if (!strncmp(pr->name, "fx.", 3)) continue;          /* the sound's processing: edited in Audio Processing */
            if (!strncmp(pr->name, "mix.", 4)) continue;         /* its place in the mix: edited in the Mixer */
            if (!strncmp(pr->name, "grade.", 6)) continue;       /* its picture processing: edited in Processors */
        }
        if (t == GR_OBJ_BANK && (!strcmp(pr->name, "running") || !strcmp(pr->name, "manual") || !strcmp(pr->name, "pos") || !strcmp(pr->name, "from") || !strcmp(pr->name, "to"))) continue;
        if (t == GR_OBJ_SCENE && !strcmp(pr->name, "draft_of")) continue;      /* kept by Greedy: which scene a draft prepares */
        wchar_t label[32];
        static const char* const kNames[][2] = {
            { "x", "Left" }, { "y", "Top" }, { "w", "Width" }, { "h", "Height" }, { "rot", "Rotation" },
            { "crop_l", "Crop left" }, { "crop_t", "Crop top" }, { "crop_r", "Crop right" }, { "crop_b", "Crop bottom" },
            { "key_color", "Key colour" }, { "key_tol", "Key tolerance" }, { "gain_db", "Gain" }, { "delay_ms", "Delay" },
            { "in_ms", "Fade in" }, { "out_ms", "Fade out" }, { "trans", "Transition" }, { "trans_ms", "Duration" },
            { "dip", "Dip colour" }, { "bg", "Background" }, { "fps", "Frame rate" }, { "res_kind", "Device kind" },
            { "key", "Device" }, { "auto_spare", "Spare takes over" }, { "using_spare", "On spare" }, { "fourcc", "Pixel format" },
            { "replay_of", "Replays" }, { "replay_secs", "Kept" }, { "replay_speed", "Speed" }, { "play_mark", "Playing mark" },
            { "sample_rate", "Sample rate" }, { "latency", "Latency" }, { "rate", "Sample rate" },
        };
        const char* nice = NULL;
        for (size_t k = 0; k < GR_COUNT(kNames); ++k) if (!strcmp(kNames[k][0], pr->name)) nice = kNames[k][1];
        swprintf(label, 32, L"%hs", nice ? nice : pr->name);
        for (wchar_t* c = label; *c; ++c) if (*c == L'_') *c = L' ';
        label[0] = (wchar_t)towupper(label[0]);
        const GrRectF r = prop_label(v, ui, x, y, w, slot, i, pr, label);
        prop_control(v, ui, slot, i, pr, o, r, NULL);
        y += rh + gap;
        if (pr->type == GR_P_COLOR && v->pick_slot == slot && v->pick_prop == i) {
            y = pick_draw(v, ui, x, y, w, o, pr);
        }
    }
    return y;
}

/* A list row with a remove button at the right */
static void obj_line(Props* v, GrUi* ui, float x, float y, float w, uint32_t id, uint32_t del, const wchar_t* text) {
    const float rh = gr_px(ui, GR_CONTROL_H), bw = gr_px(ui, 22.0f);
    obj_field(v, ui, id, (GrRectF){ x, y, w - bw - gr_px(ui, 4.0f), rh }, text, false, 0);
    gr_icon_button(ui, &v->panel, del, (GrRectF){ x + w - bw, y + (rh - bw) * 0.5f, bw, bw }, GR_ICON_CLOSE, false);
}

/* ---- Design elements: a layer's own sections ---------------------------------------------------- */

static int lp_index(const char* name) {
    int n = 0;
    const GrProp* ps = gr_props(GR_OBJ_LAYER, &n);
    for (int i = 0; i < n; ++i) if (!strcmp(ps[i].name, name)) return i;
    return -1;
}

/* One of the layer's properties as a labelled row (and its colour picker under it, if open) */
static void lrow(Props* v, GrUi* ui, float x, float* y, float w, GrLayer* l, const char* name, const wchar_t* label, const wchar_t* const* labels) {
    const int i = lp_index(name);
    if (i < 0) return;
    int n = 0;
    const GrProp* pr = &gr_props(GR_OBJ_LAYER, &n)[i];
    const GrRectF r = prop_label(v, ui, x, *y, w, 0, i, pr, label);
    prop_control(v, ui, 0, i, pr, l, r, labels);
    *y += gr_px(ui, GR_CONTROL_H) + gr_px(ui, 5.0f);
    if (pr->type == GR_P_COLOR && v->pick_slot == 0 && v->pick_prop == i) *y = pick_draw(v, ui, x, *y, w, l, pr);
}

/* Two numbers side by side under one label: x and y, width and height */
static void lpair(Props* v, GrUi* ui, float x, float* y, float w, GrLayer* l, const wchar_t* label, const char* a, const wchar_t* la, const char* b, const wchar_t* lb) {
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    const float h = gr_px(ui, GR_CONTROL_H), lw = fminf(w * 0.42f, gr_px(ui, 110.0f)), gap = gr_px(ui, 6.0f);
    const float cw = (w - lw - gap) * 0.5f, tag = gr_px(ui, 16.0f);
    if (f && label) gr_text(ui->canvas, f, x, roundf(*y + h * 0.5f + gr_font_cap(f) * 0.5f), label, GR_C_TEXT_FAINT, lw - gr_px(ui, 6.0f));
    const char* names[2] = { a, b };
    const wchar_t* tags[2] = { la, lb };
    int n = 0;
    const GrProp* ps = gr_props(GR_OBJ_LAYER, &n);
    for (int k = 0; k < 2; ++k) {
        const int i = lp_index(names[k]);
        if (i < 0) continue;
        const float cx = x + lw + (cw + gap) * (float)k;
        const GrRectF lab = { cx, *y, tag, h };
        const uint32_t lid = gr_id(KIND_OLABEL, (uint32_t)i);
        if (v->panel.hot == lid) gr_canvas_rect(ui->canvas, lab, GR_C_HOVER, gr_px(ui, 3.0f));
        if (f) gr_text(ui->canvas, f, lab.x + gr_px(ui, 2.0f), roundf(*y + h * 0.5f + gr_font_cap(f) * 0.5f), tags[k], GR_C_TEXT_FAINT, 0.0f);
        gr_hit_add(&v->panel, lid, lab, GR_CURSOR_HAND);
        wchar_t tip[300];
        const wchar_t* pt = prop_tip(ps[i].name);
        swprintf(tip, 300, L"%ls\nClick the letter to bind it to an expression", pt ? pt : tags[k]);
        gr_hit_tip(&v->panel, tip);
        prop_control(v, ui, 0, i, &ps[i], l, (GrRectF){ cx + tag, *y, cw - tag, h }, NULL);
    }
    *y += h + gr_px(ui, 5.0f);
}

/* ---- The colour picker: saturation and value, hue, opacity, the colour as text, colours used lately ---- */

static void pick_sync(Props* v, GrColor c) {
    if (c == v->pick_was) return;
    float h = v->pick_h, s = v->pick_s, val;
    gr_color_hsv(c, &h, &s, &val);
    if (val > 0.0f) v->pick_s = s;              /* black keeps the saturation it had too */
    v->pick_h = h;
    v->pick_v = val;
    v->pick_was = c;
}

static void checker(GrCanvas* c, GrRectF r, float q) {
    gr_canvas_rect(c, r, GR_RGB(0xCCCCCC), 0.0f);
    for (int k = 0; (float)k * q < r.w; ++k) {
        const float cx = r.x + (float)k * q, cw = fminf(q, r.x + r.w - cx);
        for (int j = 0; (float)j * q < r.h; ++j)
            if ((k + j) & 1) gr_canvas_rect(c, (GrRectF){ cx, r.y + (float)j * q, cw, fminf(q, r.y + r.h - (r.y + (float)j * q)) }, GR_RGB(0x888888), 0.0f);
    }
}

static float pick_draw(Props* v, GrUi* ui, float x, float y, float w, void* o, const GrProp* pr) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrColor col = color_of(o, pr);
    pick_sync(v, col);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f)), strip = gr_px(ui, 14.0f), gap = gr_px(ui, 8.0f);
    /* the square: across, white to the hue; down, to black */
    const GrRectF S = { x, y, w, roundf(fminf(w * 0.62f, gr_px(ui, 170.0f))) };
    gr_canvas_gradient(c, S, GR_RGB(0xFFFFFF), gr_color_of_hsv(v->pick_h, 1.0f, 1.0f, 0xFF), gr_px(ui, 4.0f), GR_GRAD_ACROSS_DARKEN);
    const float mx = S.x + v->pick_s * S.w, my = S.y + (1.0f - v->pick_v) * S.h, rr = gr_px(ui, 6.0f);
    gr_canvas_frame(c, (GrRectF){ mx - rr - line, my - rr - line, (rr + line) * 2.0f, (rr + line) * 2.0f }, 0, rr + line, line, GR_RGBA(0x000000, 0x90));
    gr_canvas_frame(c, (GrRectF){ mx - rr, my - rr, rr * 2.0f, rr * 2.0f }, 0, rr, line * 2.0f, GR_RGB(0xFFFFFF));
    gr_hit_add(p, gr_id(KIND_PICK, 0), S, GR_CURSOR_CROSS);
    gr_hit_tip(p, L"Saturation (across) and brightness (down)\nDrag to pick; Shift: slower");
    v->r_pick[0] = S;
    y += S.h + gap;
    /* hue: the wheel unrolled, six spans */
    const GrRectF H = { roundf(x), y, roundf(w), strip };
    for (int k = 0; k < 6; ++k) {
        const float x0 = roundf(H.x + H.w * (float)k / 6.0f), x1 = roundf(H.x + H.w * (float)(k + 1) / 6.0f);   /* whole pixels: no seams */
        gr_canvas_gradient(c, (GrRectF){ x0, H.y, x1 - x0, H.h }, gr_color_of_hsv(60.0f * (float)k, 1, 1, 0xFF), gr_color_of_hsv(60.0f * (float)(k + 1), 1, 1, 0xFF), 0.0f, GR_GRAD_ACROSS);
    }
    const float hx = roundf(H.x + H.w * v->pick_h / 360.0f);
    gr_canvas_frame(c, (GrRectF){ hx - gr_px(ui, 3.0f), H.y - line * 2.0f, gr_px(ui, 6.0f), H.h + line * 4.0f }, 0, gr_px(ui, 2.0f), line * 2.0f, GR_RGB(0xFFFFFF));
    gr_hit_add(p, gr_id(KIND_PICK, 1), (GrRectF){ H.x, H.y - gr_px(ui, 3.0f), H.w, H.h + gr_px(ui, 6.0f) }, GR_CURSOR_SIZEWE);
    gr_hit_tip(p, L"Hue");
    v->r_pick[1] = H;
    y += strip + gap;
    /* opacity, over a checkerboard */
    const GrRectF A = { x, y, w, strip };
    checker(c, A, strip * 0.5f);
    gr_canvas_gradient(c, A, col & 0x00FFFFFFu, col | 0xFF000000u, 0.0f, GR_GRAD_ACROSS);
    const float ax = roundf(A.x + A.w * (float)(col >> 24) / 255.0f);
    gr_canvas_frame(c, (GrRectF){ ax - gr_px(ui, 3.0f), A.y - line * 2.0f, gr_px(ui, 6.0f), A.h + line * 4.0f }, 0, gr_px(ui, 2.0f), line * 2.0f, GR_RGB(0xFFFFFF));
    gr_hit_add(p, gr_id(KIND_PICK, 2), (GrRectF){ A.x, A.y - gr_px(ui, 3.0f), A.w, A.h + gr_px(ui, 6.0f) }, GR_CURSOR_SIZEWE);
    gr_hit_tip(p, L"Opacity");
    v->r_pick[2] = A;
    y += strip + gap;
    /* the colour as text, and in numbers */
    wchar_t text[64];
    const float rh = gr_px(ui, GR_CONTROL_H), tw = fminf(w * 0.5f, gr_px(ui, 130.0f));
    gr_color_text(col, text, 64);
    obj_field(v, ui, gr_id(KIND_PICK, 3), (GrRectF){ x, y, tw, rh }, text, false, col ? col : 0x01000000u);
    gr_hit_tip(p, L"The colour as text\n#RRGGBB, #AARRGGBB (AA: opacity, 00 clear to FF solid) or #RGB");
    swprintf(text, 64, L"H %.0f\x00B0  S %.0f  B %.0f  A %.0f%%", v->pick_h, v->pick_s * 100.0f, v->pick_v * 100.0f, (float)(col >> 24) * 100.0f / 255.0f);
    GrFont* fs = font(ui, 400, 10.0f);
    if (fs) gr_text(c, fs, x + tw + gr_px(ui, 8.0f), roundf(y + rh * 0.5f + gr_font_cap(fs) * 0.5f), text, GR_C_TEXT_FAINT, w - tw - gr_px(ui, 8.0f));
    y += rh + gap;
    /* colours picked lately */
    if (v->nrecent) {
        const float s = gr_px(ui, 18.0f), sg = gr_px(ui, 5.0f);
        for (int k = 0; k < v->nrecent && (s + sg) * (float)(k + 1) <= w + sg; ++k) {
            const GrRectF b = { x + (s + sg) * (float)k, y, s, s };
            checker(c, b, s * 0.5f);
            gr_canvas_frame(c, b, v->recent[k], 0.0f, line, p->hot == gr_id(KIND_PICKREC, (uint32_t)k) ? GR_RGB(0xFFFFFF) : GR_RGBA(0xFFFFFF, 0x30));
            gr_hit_add(p, gr_id(KIND_PICKREC, (uint32_t)k), b, GR_CURSOR_HAND);
            gr_color_text(v->recent[k], text, 64);
            gr_hit_tip(p, text);
        }
        y += s + gap;
    }
    return y + gr_px(ui, 2.0f);
}

/* ---- Paints: none, a colour, or a gradient with its stops ---- */

static GrPaint* paint_of(GrLayer* l, int which) { return which ? &l->stroke.paint : &l->fill; }

static float paint_editor(Props* v, GrUi* ui, float x, float y, float w, GrLayer* l, int which) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrPaint* pt = paint_of(l, which);
    const char* pre = which ? "stroke" : "fill";
    char nm[40];
    const float rh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 5.0f), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    static const wchar_t* const kWhat[] = { L"None", L"Colour", L"Gradient" };
    static const wchar_t* const kGrad[] = { L"Linear", L"Radial", L"Angle", L"Diamond" };
    const int what = pt->kind == GR_PAINT_NONE ? 0 : pt->kind == GR_PAINT_SOLID ? 1 : 2;
    /* the whole width: the section's title says what it paints */
    GrRectF r = { x, y, w, rh };
    gr_segmented(ui, p, which ? KIND_OPAINT1 : KIND_OPAINT0, r, kWhat, 3, what, true);
    gr_hit_tip_id(p, gr_id(which ? KIND_OPAINT1 : KIND_OPAINT0, 2), L"Gradient\nTwo to eight colours blended across the shape: linear, radial, around an angle, or diamond");
    y += rh + gap;
    if (what == 1) { snprintf(nm, 40, "%s.color", pre); lrow(v, ui, x, &y, w, l, nm, L"Colour", NULL); return y; }
    if (what != 2) return y;
    r = (GrRectF){ x, y, w, rh };
    gr_segmented(ui, p, which ? KIND_OGRAD1 : KIND_OGRAD0, r, kGrad, 4, GR_CLAMP(pt->kind - GR_PAINT_LINEAR, 0, 3), true);
    y += rh + gap;
    /* The bar: the gradient as it is, its stops under it */
    const int n = GR_CLAMP(pt->stops, 1, GR_STOPS);
    int* sel = &v->stop_sel[which];
    if (*sel >= n) *sel = n - 1;
    if (*sel < 0) *sel = 0;
    const float hw = gr_px(ui, 6.0f);
    const GrRectF B = { roundf(x + hw), y, roundf(w - hw * 2.0f), gr_px(ui, 22.0f) };
    v->r_gbar[which] = B;
    checker(c, B, B.h * 0.5f);
    /* each span between stops blended as the renderer blends it (premultiplied), so the bar is the truth */
    gr_canvas_rect(c, (GrRectF){ B.x, B.y, fmaxf(0.0f, roundf(B.x + B.w * pt->stop[0].at) - B.x), B.h }, pt->stop[0].color, 0.0f);
    for (int k = 0; k + 1 < n; ++k) {
        const float x0 = roundf(B.x + B.w * pt->stop[k].at), x1 = roundf(B.x + B.w * pt->stop[k + 1].at);
        if (x1 - x0 >= 0.5f) gr_canvas_gradient(c, (GrRectF){ x0, B.y, x1 - x0, B.h }, pt->stop[k].color, pt->stop[k + 1].color, 0.0f, GR_GRAD_ACROSS);
    }
    const float xe = roundf(B.x + B.w * pt->stop[n - 1].at);
    gr_canvas_rect(c, (GrRectF){ xe, B.y, B.x + B.w - xe, B.h }, pt->stop[n - 1].color, 0.0f);
    gr_canvas_frame(c, B, 0, 0.0f, line, GR_RGBA(0xFFFFFF, 0x30));
    gr_hit_add(p, gr_id(KIND_OGBAR, (uint32_t)which), B, GR_CURSOR_CROSS);
    gr_hit_tip(p, L"Gradient\nClick the bar to add a stop there, coloured as the gradient is; drag a stop to move it, or down off the bar to remove it");
    y += B.h + gr_px(ui, 3.0f);
    const float th = gr_px(ui, 14.0f);
    for (int k = 0; k < n; ++k) {
        const bool on = k == *sel, going = v->stop_drag == ((which << 8 | k) + 1) && v->stop_off;
        const float sx = roundf(B.x + B.w * pt->stop[k].at);
        const GrRectF hb = { sx - hw, y, hw * 2.0f, th };
        gr_canvas_rect(c, (GrRectF){ sx - line * 0.5f, y - gr_px(ui, 3.0f), line, gr_px(ui, 3.0f) }, on ? GR_RGB(0xFFFFFF) : GR_C_TEXT_FAINT, 0.0f);
        if (!going) checker(c, (GrRectF){ hb.x + line, hb.y + line, hb.w - line * 2.0f, hb.h - line * 2.0f }, hw * 0.5f);
        gr_canvas_frame(c, hb, going ? GR_RGBA(0xFFFFFF, 0x10) : pt->stop[k].color, gr_px(ui, 3.0f), on ? line * 2.0f : line, on ? GR_RGB(0xFFFFFF) : GR_RGBA(0xFFFFFF, 0x60));
        gr_hit_add(p, gr_id(KIND_OSTOPH, (uint32_t)(which << 8 | k)), (GrRectF){ hb.x - gr_px(ui, 2.0f), hb.y - gr_px(ui, 2.0f), hb.w + gr_px(ui, 4.0f), hb.h + gr_px(ui, 4.0f) }, GR_CURSOR_SIZEWE);
        gr_hit_tip(p, going ? L"Let go to remove this stop" : L"A stop\nDrag along to move it, down off the bar to remove it; its colour and place are below");
    }
    y += th + gr_px(ui, 8.0f);
    /* the stop selected: its colour and place; a stop removed, the gradient turned round */
    snprintf(nm, 40, "%s.stop%d.color", pre, *sel + 1);
    lrow(v, ui, x, &y, w, l, nm, L"Stop colour", NULL);
    snprintf(nm, 40, "%s.stop%d.at", pre, *sel + 1);
    lrow(v, ui, x, &y, w, l, nm, L"Stop place", NULL);
    {
        const float bw = gr_px(ui, 26.0f), bx = x + w - bw * 2.0f - gr_px(ui, 4.0f);
        gr_icon_button(ui, p, gr_id(KIND_OSTOPACT, (uint32_t)(which << 4 | 0)), (GrRectF){ bx, y, bw, rh }, GR_ICON_SWAP, false);
        gr_hit_tip(p, L"Reverse\nThe gradient turned end for end");
        gr_icon_button(ui, p, gr_id(KIND_OSTOPACT, (uint32_t)(which << 4 | 1)), (GrRectF){ bx + bw + gr_px(ui, 4.0f), y, bw, rh }, GR_ICON_TRASH, false);
        gr_hit_tip(p, n > 2 ? L"Remove the stop selected" : L"A gradient keeps two stops at least");
        GrFont* fs = font(ui, 400, 10.0f);
        wchar_t cnt[40];
        swprintf(cnt, 40, L"%d of %d stops", n, GR_STOPS);
        if (fs) gr_text(c, fs, x, roundf(y + rh * 0.5f + gr_font_cap(fs) * 0.5f), cnt, GR_C_TEXT_FAINT, bx - x);
        y += rh + gap;
    }
    if (pt->kind == GR_PAINT_LINEAR || pt->kind == GR_PAINT_ANGULAR) { snprintf(nm, 40, "%s.angle", pre); lrow(v, ui, x, &y, w, l, nm, L"Angle", NULL); }
    if (pt->kind != GR_PAINT_LINEAR) {
        char a[40], b[40];
        snprintf(a, 40, "%s.cx", pre);
        snprintf(b, 40, "%s.cy", pre);
        lpair(v, ui, x, &y, w, l, L"Centre", a, L"X", b, L"Y");
    }
    snprintf(nm, 40, "%s.scale", pre);
    lrow(v, ui, x, &y, w, l, nm, L"Scale", NULL);
    return y;
}

/* A layer's sections: what it is and where, then (an element's) shape, fill, stroke, text, effects, parameters */
static float layer_sections(Props* v, GrUi* ui, GrRectF E, float x, float w, float y, GrLayer* l) {
    GrPanel* p = &v->panel;
    const float rh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 5.0f);
    const bool element = l->kind != GR_LK_SOURCE, group = l->kind == GR_LK_GROUP;
    wchar_t text[300];
    if (section(v, ui, E.x, E.w, &y, PS_LAYER)) {
        lrow(v, ui, x, &y, w, l, "name", L"Name", NULL);
        lrow(v, ui, x, &y, w, l, "id", L"Id", NULL);
        lrow(v, ui, x, &y, w, l, "class", L"Classes", NULL);
        if (!element) lrow(v, ui, x, &y, w, l, "source", L"Source", NULL);
        lpair(v, ui, x, &y, w, l, L"Position", "x", L"X", "y", L"Y");
        lpair(v, ui, x, &y, w, l, L"Size", "w", L"W", "h", L"H");
        lrow(v, ui, x, &y, w, l, "rot", L"Rotation", NULL);
        lrow(v, ui, x, &y, w, l, "opacity", L"Opacity", NULL);
        lrow(v, ui, x, &y, w, l, "blend", L"Blend", NULL);
        lrow(v, ui, x, &y, w, l, "visible", L"Shown", NULL);
        lrow(v, ui, x, &y, w, l, "locked", L"Locked", NULL);
        lrow(v, ui, x, &y, w, l, "clipped", L"Clip to below", NULL);
        if (element) lrow(v, ui, x, &y, w, l, "blur", L"Blur", NULL);
        y += gr_px(ui, 4.0f);
    }
    if (!element) {
        /* a source's picture and sound, as layers always had */
        if (section(v, ui, E.x, E.w, &y, PS_PICTURE)) {
            lpair(v, ui, x, &y, w, l, L"Crop", "crop_l", L"L", "crop_r", L"R");
            lpair(v, ui, x, &y, w, l, NULL, "crop_t", L"T", "crop_b", L"B");
            lrow(v, ui, x, &y, w, l, "key_color", L"Key colour", NULL);
            lrow(v, ui, x, &y, w, l, "key_tol", L"Key tolerance", NULL);
            lrow(v, ui, x, &y, w, l, "in_ms", L"Fade in", NULL);
            lrow(v, ui, x, &y, w, l, "out_ms", L"Fade out", NULL);
            y += gr_px(ui, 4.0f);
        }
        if (section(v, ui, E.x, E.w, &y, PS_SOUND)) {
            lrow(v, ui, x, &y, w, l, "gain_db", L"Gain", NULL);
            lrow(v, ui, x, &y, w, l, "pan", L"Pan", NULL);
            lrow(v, ui, x, &y, w, l, "mute", L"Mute", NULL);
            lrow(v, ui, x, &y, w, l, "delay_ms", L"Delay", NULL);
            lrow(v, ui, x, &y, w, l, "sync", L"Sync group", NULL);
            y += gr_px(ui, 4.0f);
        }
        return y;
    }
    const bool shaped = l->kind == GR_LK_RECT || l->kind == GR_LK_POLYGON || l->kind == GR_LK_STAR || group;
    if (shaped && section(v, ui, E.x, E.w, &y, PS_SHAPE)) {
        if (l->kind == GR_LK_RECT || group) {
            /* the corners: all at once, or each */
            const GrRectF r = obj_row(ui, x, y, w, L"Corners");
            const bool same = l->radius[0] == l->radius[1] && l->radius[1] == l->radius[2] && l->radius[2] == l->radius[3];
            if (same) swprintf(text, 300, L"%g", l->radius[0]);
            else swprintf(text, 300, L"%g  %g  %g  %g", l->radius[0], l->radius[1], l->radius[2], l->radius[3]);
            obj_field(v, ui, gr_id(KIND_OCORNERS, 0), r, text, same, 0);
            gr_hit_tip(p, L"Corner radius\nOne number rounds every corner (drag to change it); four (top left, top right, bottom right, bottom left) round each its own");
            y += rh + gap;
        }
        if (l->kind == GR_LK_POLYGON) lrow(v, ui, x, &y, w, l, "sides", L"Sides", NULL);
        if (l->kind == GR_LK_STAR) { lrow(v, ui, x, &y, w, l, "sides", L"Points", NULL); lrow(v, ui, x, &y, w, l, "inner", L"Inner radius", NULL); }
        if (group) {
            lrow(v, ui, x, &y, w, l, "clip", L"Clip content", NULL);
            lrow(v, ui, x, &y, w, l, "repeat", L"Repeat", NULL);
            if (l->repeat > 0 || gr_layer_bound(l, "repeat")) {
                lpair(v, ui, x, &y, w, l, L"Each copy", "repeat.dx", L"X", "repeat.dy", L"Y");
                note_wrap(ui, x, &y, w, L"Inside, {i} is the copy's number (from 0) and {n} how many. Bind Repeat to a parameter for a row per entry.", GR_C_TEXT_FAINT);
            }
        }
        y += gr_px(ui, 4.0f);
    }
    if (section(v, ui, E.x, E.w, &y, PS_FILL)) { y = paint_editor(v, ui, x, y, w, l, 0); y += gr_px(ui, 4.0f); }
    if (!group && section(v, ui, E.x, E.w, &y, PS_STROKE)) {
        y = paint_editor(v, ui, x, y, w, l, 1);
        if (l->stroke.paint.kind != GR_PAINT_NONE) {
            static const wchar_t* const kAlign[] = { L"Inside", L"Centre", L"Outside" };
            static const wchar_t* const kJoin[] = { L"Miter", L"Round", L"Bevel" };
            static const wchar_t* const kCap[] = { L"Butt", L"Round", L"Square" };
            lrow(v, ui, x, &y, w, l, "stroke.width", L"Width", NULL);
            lrow(v, ui, x, &y, w, l, "stroke.align", L"Align", kAlign);
            lrow(v, ui, x, &y, w, l, "stroke.join", L"Corners", kJoin);
            if (l->stroke.join == GR_JOIN_MITER) lrow(v, ui, x, &y, w, l, "stroke.miter", L"Miter limit", NULL);
            lrow(v, ui, x, &y, w, l, "stroke.cap", L"Ends", kCap);
            lpair(v, ui, x, &y, w, l, L"Dash, gap", "stroke.dash", L"D", "stroke.gap", L"G");
        }
        y += gr_px(ui, 4.0f);
    }
    if (l->kind == GR_LK_TEXT && section(v, ui, E.x, E.w, &y, PS_TEXT)) {
        static const wchar_t* const kAlign[] = { L"Left", L"Centre", L"Right" };
        static const wchar_t* const kV[] = { L"Top", L"Middle", L"Bottom" };
        static const wchar_t* const kFit[] = { L"As set", L"Shrink" };
        lrow(v, ui, x, &y, w, l, "text", L"Text", NULL);
        lrow(v, ui, x, &y, w, l, "text.font", L"Font", NULL);
        lpair(v, ui, x, &y, w, l, L"Size, weight", "text.size", L"S", "text.weight", L"W");
        lrow(v, ui, x, &y, w, l, "text.italic", L"Italic", NULL);
        lrow(v, ui, x, &y, w, l, "text.upper", L"Capitals", NULL);
        lrow(v, ui, x, &y, w, l, "text.align", L"Align", kAlign);
        lrow(v, ui, x, &y, w, l, "text.valign", L"Vertical", kV);
        lrow(v, ui, x, &y, w, l, "text.fit", L"Fit", kFit);
        lrow(v, ui, x, &y, w, l, "text.line", L"Line height", NULL);
        lrow(v, ui, x, &y, w, l, "text.tracking", L"Tracking", NULL);
        y += gr_px(ui, 4.0f);
    }
    if (section(v, ui, E.x, E.w, &y, PS_EFFECTS)) {
        static const char* const kFx[GR_FX_KINDS] = { "shadow", "inner_shadow", "glow", "inner_glow" };
        static const wchar_t* const kFxName[GR_FX_KINDS] = { L"Drop shadow", L"Inner shadow", L"Outer glow", L"Inner glow" };
        char nm[48];
        for (int k = 0; k < GR_FX_KINDS; ++k) {
            snprintf(nm, 48, "%s.on", kFx[k]);
            lrow(v, ui, x, &y, w, l, nm, kFxName[k], NULL);
            if (!l->fx[k].on) continue;
            const float ix = x + gr_px(ui, 10.0f), iw = w - gr_px(ui, 10.0f);
            snprintf(nm, 48, "%s.color", kFx[k]);    lrow(v, ui, ix, &y, iw, l, nm, L"Colour", NULL);
            snprintf(nm, 48, "%s.opacity", kFx[k]);  lrow(v, ui, ix, &y, iw, l, nm, L"Opacity", NULL);
            snprintf(nm, 48, "%s.blend", kFx[k]);    lrow(v, ui, ix, &y, iw, l, nm, L"Blend", NULL);
            if (k == GR_FX_SHADOW || k == GR_FX_INNER_SHADOW) {
                snprintf(nm, 48, "%s.angle", kFx[k]);    lrow(v, ui, ix, &y, iw, l, nm, L"Angle", NULL);
                snprintf(nm, 48, "%s.distance", kFx[k]); lrow(v, ui, ix, &y, iw, l, nm, L"Distance", NULL);
            }
            snprintf(nm, 48, "%s.size", kFx[k]);     lrow(v, ui, ix, &y, iw, l, nm, L"Size", NULL);
            snprintf(nm, 48, "%s.spread", kFx[k]);   lrow(v, ui, ix, &y, iw, l, nm, k == GR_FX_INNER_SHADOW || k == GR_FX_INNER_GLOW ? L"Choke" : L"Spread", NULL);
        }
        note_wrap(ui, x, &y, w, L"Each effect is made from the shape itself, never from another effect's result.", GR_C_TEXT_FAINT);
    }
    if (group && section(v, ui, E.x, E.w, &y, PS_LPARAMS)) {
        /* a container's parameters: what its layers' expressions read ({name}), set live by tasks */
        for (size_t i = 0; i < l->params.count; ++i) {
            swprintf(text, 300, L"%ls = %ls", l->params.items[i].name, l->params.items[i].def);
            obj_line(v, ui, x, y, w, gr_id(KIND_OLPARAM, (uint32_t)i), gr_id(KIND_ODEL, (uint32_t)(0x40000 | i)), text);
            y += rh + gap;
        }
        if (v->ed_kind == ED_NEW_LPARAM) obj_field(v, ui, gr_id(KIND_OLPARAM, 0xFFFF), (GrRectF){ x, y, w, rh }, L"", false, 0);
        else gr_button(ui, p, gr_id(KIND_OLPARAM, 0xFFFF), (GrRectF){ x, y, gr_button_width(ui, L"Parameter", GR_ICON_PLUS), rh }, L"Parameter", GR_ICON_PLUS, false, true);
        gr_hit_tip(p, L"A parameter\nname = value. Layers inside read it as {name}: in a text, a colour mapped from an option ({team | home: #E33, else: #888}), a number, or as Repeat's count. Tasks change it live.");
        y += rh + gap;
        note_wrap(ui, x, &y, w, L"name = value \x00B7 tasks: set Scene/Group param.name value", GR_C_TEXT_FAINT);
    }
    if (section(v, ui, E.x, E.w, &y, PS_BINDS)) {
        for (size_t i = 0; i < l->binds.count; ++i) {
            swprintf(text, 300, L"%hs = %ls", l->binds.items[i].prop, l->binds.items[i].expr);
            obj_line(v, ui, x, y, w, gr_id(KIND_OBIND, (uint32_t)i), gr_id(KIND_ODEL, (uint32_t)(0x80000 | i)), text);
            y += rh + gap;
        }
        if (v->ed_kind == ED_NEW_BIND) obj_field(v, ui, gr_id(KIND_OBIND, 0xFFFF), (GrRectF){ x, y, w, rh }, L"", false, 0);
        else gr_button(ui, p, gr_id(KIND_OBIND, 0xFFFF), (GrRectF){ x, y, gr_button_width(ui, L"Bind", GR_ICON_PLUS), rh }, L"Bind", GR_ICON_PLUS, false, true);
        gr_hit_tip(p, L"Bind a property\nproperty = expression, such as  text = Goal for {team}!  or  fill.color = {team | home: #E33, away: #36F, else: #888}. Or click a property's name above.");
        y += rh + gap;
    }
    return y;
}

static float draw_object(Props* v, GrUi* ui, GrRectF E) {
    GrPanel* p = &v->panel;
    const float pad = gr_px(ui, GR_PAD), x = E.x + pad, w = E.w - pad * 2.0f - gr_px(ui, 6.0f);
    const float rh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 5.0f);
    const float top = E.y - v->scroll.pos;
    float y = top;
    wchar_t text[300];
    for (int slot = 0; slot < 2; ++slot) {
        GrObjType t;
        void* o = obj_at(v, slot, &t);
        if (!o) continue;
        static const int kSec[GR_OBJ_TYPES] = { PS_SOURCE, PS_SCENE, PS_LAYER, PS_BANK, PS_TASK };
        if (t == GR_OBJ_LAYER) {
            /* a layer: its own sections, an element's design ones among them */
            y = layer_sections(v, ui, E, x, w, y, (GrLayer*)o);
            if (((GrLayer*)o)->kind != GR_LK_SOURCE) break;      /* an element shows no source */
        } else if (section(v, ui, E.x, E.w, &y, kSec[t])) {
            y = obj_props(v, ui, x, y, w, slot, t, o);
            y += gr_px(ui, 4.0f);
        }
        if (t == GR_OBJ_SOURCE && ((GrSource*)o)->kind == GR_SRC_TITLE && section(v, ui, E.x, E.w, &y, PS_FIELDS)) {
            /* A title's texts: what its template shows, set live by tasks (FIELD) */
            const GrSource* s = (const GrSource*)o;
            for (size_t i = 0; i < s->fields.count && i < 0xFFFF; ++i) {
                swprintf(text, 300, L"%hs", s->fields.items[i].key);
                const GrRectF r = obj_row(ui, x, y, w, text);
                obj_line(v, ui, r.x, y, r.w, gr_id(KIND_OFIELD, (uint32_t)(slot << 16 | i)), gr_id(KIND_ODEL, (uint32_t)(0x20000 | slot << 16 | i)), s->fields.items[i].value);
                y += rh + gap;
            }
            const float bw = gr_button_width(ui, L"Field", GR_ICON_PLUS);
            if (v->ed_kind == ED_NEW_FIELD) obj_field(v, ui, HIT_OADD_FIELD, (GrRectF){ x, y, w, rh }, L"", false, 0);
            else gr_button(ui, p, HIT_OADD_FIELD, (GrRectF){ x, y, bw, rh }, L"Field", GR_ICON_PLUS, false, true);
            y += rh + gap;
            note(ui, x, &y, w, L"New field: key = text. Tasks set it with FIELD.", GR_C_TEXT_FAINT);
        }
        if (t == GR_OBJ_TASK) {
            GrTask* tk = (GrTask*)o;
            if (section(v, ui, E.x, E.w, &y, PS_PARAMS)) {
                for (size_t i = 0; i < tk->params.count; ++i) {
                    swprintf(text, 300, L"$%ls = %ls", tk->params.items[i].name, tk->params.items[i].def);
                    obj_line(v, ui, x, y, w, gr_id(KIND_OPARAM, (uint32_t)i), gr_id(KIND_ODEL, (uint32_t)(0x10000 | i)), text);
                    y += rh + gap;
                }
                if (v->ed_kind == ED_NEW_PARAM) obj_field(v, ui, HIT_OADD_PARAM, (GrRectF){ x, y, w, rh }, L"", false, 0);
                else gr_button(ui, p, HIT_OADD_PARAM, (GrRectF){ x, y, gr_button_width(ui, L"Parameter", GR_ICON_PLUS), rh }, L"Parameter", GR_ICON_PLUS, false, true);
                y += rh + gap;
                note(ui, x, &y, w, L"name = default. Steps use it as $name, or $1, $2\x2026", GR_C_TEXT_FAINT);
            }
            if (section(v, ui, E.x, E.w, &y, PS_STEPS)) {
                GrFont* small = font(ui, 400, 10.0f);
                for (size_t i = 0; i < tk->steps.count; ++i) {
                    gr_step_text(&tk->steps.items[i], text, 300);
                    swprintf(v->num, 8, L"%zu", i + 1);
                    if (small) gr_text(ui->canvas, small, x, roundf(y + rh * 0.5f + gr_font_cap(small) * 0.5f), v->num, GR_C_TEXT_FAINT, 0.0f);
                    obj_line(v, ui, x + gr_px(ui, 18.0f), y, w - gr_px(ui, 18.0f), gr_id(KIND_OSTEP, (uint32_t)i), gr_id(KIND_ODEL, (uint32_t)i), text);
                    y += rh + gap;
                }
                if (v->ed_kind == ED_NEW_STEP) obj_field(v, ui, HIT_OADD_STEP, (GrRectF){ x, y, w, rh }, L"", false, 0);
                else gr_button(ui, p, HIT_OADD_STEP, (GrRectF){ x, y, gr_button_width(ui, L"Step", GR_ICON_PLUS), rh }, L"Step", GR_ICON_PLUS, false, true);
                gr_hit_tip(p, L"Add a step, written as text\nIn Timeline steps are added from a menu, with nothing to write. Here: show, hide, toggle, set, field, program, cut, auto, wait, run\x2026");
                y += rh + gap;
                note(ui, x, &y, w, L"The same steps as in Timeline, as text:", GR_C_TEXT_FAINT);
                note(ui, x, &y, w, L"action | what | property | value", GR_C_TEXT_FAINT);
            }
            if (section(v, ui, E.x, E.w, &y, PS_RUN)) {
                const GrRectF r = obj_row(ui, x, y, w, L"Arguments");
                obj_field(v, ui, HIT_OARGS, r, v->args[0] ? v->args : L"(the defaults)", false, 0);
                y += rh + gap;
                gr_button(ui, p, HIT_ORUN, (GrRectF){ x, y, gr_button_width(ui, L"Run live", GR_ICON_PLAY), rh }, L"Run live", GR_ICON_PLAY, true, tk->steps.count > 0 || tk->tracks.count > 0);
                gr_hit_tip(p, L"Run live\nRuns the task for real, on what is on air");
                y += rh + gap;
                note(ui, x, &y, w, L"Values in order, separated by ;", GR_C_TEXT_FAINT);
            }
        }
    }
    if (gr_studio()->error[0]) note(ui, x, &y, w, gr_studio()->error, GR_C_WARN);
    return y - top;
}

/* Starts editing a text: what it holds now in the box */
static void obj_edit(Props* v, int kind, uint32_t id, const wchar_t* text, float x) {
    v->ed_kind = kind;
    v->ed_id = id;
    gr_textbox_set(&v->ed, text);
    (void)x;
    v->ed.anchor = 0;           /* all of it selected: typing replaces it */
    v->ed.caret = v->ed.len;
    gr_panel_damage_all(&v->panel);
}

static void obj_commit(Props* v) {
    if (v->ed_kind < 0) return;
    const int kind = v->ed_kind;
    const uint32_t id = v->ed_id;
    v->ed_kind = -1;
    GrProduction* P = gr_studio();
    P->error[0] = 0;
    const wchar_t* t = v->ed.text;
    GrObjType ty;
    const uint32_t idx = gr_id_index(id);
    switch (kind) {
        case ED_PROP: obj_set_text(v, (int)(gr_id_kind(id) - KIND_OBJ0), (int)idx, t); break;
        case ED_FIELD: case ED_NEW_FIELD: {
            GrSource* s = (GrSource*)obj_at(v, kind == ED_FIELD ? (int)(idx >> 16) : (v->sel.obj_type == GR_OBJ_LAYER ? 1 : 0), &ty);
            if (!s || ty != GR_OBJ_SOURCE) break;
            char key[24];
            const wchar_t* val = t;
            if (kind == ED_FIELD) {
                const size_t i = idx & 0xFFFF;
                if (i >= s->fields.count) break;
                strcpy(key, s->fields.items[i].key);
            } else {
                const wchar_t* eq = wcschr(t, L'=');
                if (!eq) { swprintf(P->error, 160, L"A field is key = text"); break; }
                int n = 0;
                for (const wchar_t* c = t; c < eq && n < 23; ++c) if (*c != L' ') key[n++] = (char)(*c < 128 ? *c : '_');
                key[n] = 0;
                val = eq + 1;
                while (*val == L' ') val++;
                if (!n) break;
            }
            gr_src_field(P, s, key, val);
            if (gr_studio_recording()) gr_studio_record(GR_ACT_FIELD, s->name, key, val);
            break;
        }
        case ED_PARAM: case ED_NEW_PARAM: {
            GrTask* tk = (GrTask*)obj_at(v, 0, &ty);
            if (!tk || ty != GR_OBJ_TASK) break;
            const wchar_t* s = t;
            while (*s == L' ' || *s == L'$') s++;
            const wchar_t* eq = wcschr(s, L'=');
            GrParam np;
            memset(&np, 0, sizeof np);
            int n = 0;
            for (const wchar_t* c = s; *c && c != eq && n < 31; ++c) if (*c != L' ') np.name[n++] = *c;
            if (!n) break;
            if (eq) { eq++; while (*eq == L' ') eq++; wcsncpy(np.def, eq, 95); }
            if (kind == ED_PARAM && idx < tk->params.count) tk->params.items[idx] = np;
            else gr_vec_push(&tk->params, np);
            gr_prod_touch(P, GR_OBJ_TASK, tk->id);
            break;
        }
        case ED_STEP: case ED_NEW_STEP: {
            GrTask* tk = (GrTask*)obj_at(v, 0, &ty);
            GrStep st;
            if (!tk || ty != GR_OBJ_TASK) break;
            if (!t[0]) break;
            if (!gr_step_parse(t, &st)) { swprintf(P->error, 160, L"Not an action Greedy knows: %.40ls", t); break; }
            if (kind == ED_STEP && idx < tk->steps.count) tk->steps.items[idx] = st;
            else gr_vec_push(&tk->steps, st);
            gr_prod_touch(P, GR_OBJ_TASK, tk->id);
            break;
        }
        case ED_ARGS: wcsncpy(v->args, t, GR_COUNT(v->args) - 1); break;
        default: design_commit(v, kind, id, t); break;
    }
    gr_panel_damage_all(&v->panel);
}

static void obj_run(Props* v) {
    GrObjType ty;
    GrTask* tk = (GrTask*)obj_at(v, 0, &ty);
    if (!tk || ty != GR_OBJ_TASK) return;
    wchar_t buf[GR_COUNT(v->args)], *args[8];
    int n = 0;
    wcscpy(buf, v->args);
    for (wchar_t* s = buf; *s && n < 8;) {
        while (*s == L' ') s++;
        args[n++] = s;
        wchar_t* semi = wcschr(s, L';');
        if (!semi) break;
        *semi = 0;
        s = semi + 1;
    }
    gr_animate_stop(gr_studio_animator(), gr_studio());     /* for real: nothing is left posed meanwhile */
    gr_task_run(gr_studio(), tk->id, (const wchar_t* const*)args, n, gr_now());
}

/* ---- Choosing from a list: one of a property's values, or what an id points to -------------------- */

static bool parented(const GrScene* sc, GrObjId layer, GrObjId under) {       /* is it inside that one? */
    const GrLayer* l = gr_layer_get((GrScene*)sc, layer, NULL);
    for (int k = 0; l && l->parent && k < 64; ++k) { if (l->parent == under) return true; l = gr_layer_get((GrScene*)sc, l->parent, NULL); }
    return false;
}

static void choose_open(Props* v, uint32_t id) {
    GrObjType t;
    const int slot = (int)(gr_id_kind(id) - KIND_OBJ0), prop = (int)gr_id_index(id);
    void* o = obj_at(v, slot, &t);
    int n = 0;
    const GrProp* props = o ? gr_props(t, &n) : NULL;
    if (!o || prop >= n) return;
    const GrProp* pr = &props[prop];
    GrProduction* P = gr_studio();
    const double now = gr_prop_num(o, pr);
    v->pop_id = id;
    v->pop_obj = v->sel.obj;
    gr_popup_open(&v->pop, KIND_OPOP, gr_hit_rect(&v->panel, id), 0);
    gr_panel_damage_all(&v->panel);
    GrPopItem* it;
    if (pr->type == GR_P_ENUM) {
        const wchar_t* const* labels = NULL;
        for (int i = 0; i < v->ndrops; ++i) if (v->drops[i].id == id) labels = v->drops[i].labels;
        for (int i = 0; i < pr->count; ++i) {
            wchar_t s[32];
            if (labels) swprintf(s, 32, L"%.31ls", labels[i]);
            else { swprintf(s, 32, L"%hs", pr->names[i]); s[0] = (wchar_t)towupper(s[0]); }
            it = gr_popup_add(&v->pop, s, i, true);
            if (it) it->checked = i == (int)now;
        }
        return;
    }
    const bool task = t == GR_OBJ_TASK;
    const bool scenes = !strcmp(pr->name, "scene") || t == GR_OBJ_BANK, groups = !strcmp(pr->name, "parent");
    it = gr_popup_add(&v->pop, task ? L"Any scene" : groups ? L"In no group" : L"None", 0, true);
    if (it) { it->checked = now == 0.0; if (task) wcscpy(it->tip, L"Not tied to one scene: it shows with every scene's tasks"); }
    if (groups) {
        const GrScene* sc = gr_scene_get(P, v->sel.scene);
        for (size_t i = 0; sc && i < sc->layers.count; ++i) {
            const GrLayer* l = &sc->layers.items[i];
            if (l->kind != GR_LK_GROUP || l->id == v->sel.obj || parented(sc, l->id, v->sel.obj)) continue;
            it = gr_popup_add(&v->pop, l->name, (int)l->id, true);
            if (it) it->checked = l->id == (GrObjId)now;
        }
    } else if (scenes && strcmp(pr->name, "stinger")) {
        for (size_t i = 0; i < P->scenes.count; ++i) {
            const GrScene* sc = &P->scenes.items[i];
            if (sc->draft_of) continue;
            it = gr_popup_add(&v->pop, sc->name, (int)sc->id, true);
            if (it) { it->checked = sc->id == (GrObjId)now; it->icon = GR_ICON_MONITOR; }
        }
    } else {
        for (size_t i = 0; i < P->sources.count; ++i) {
            const GrSource* s = &P->sources.items[i];
            if (t == GR_OBJ_SOURCE && s->id == ((const GrSource*)o)->id) continue;
            it = gr_popup_add(&v->pop, s->name, (int)s->id, true);
            if (it) { it->checked = s->id == (GrObjId)now; swprintf(it->detail, 48, L"%hs", gr_src_kind_names[s->kind]); }
        }
    }
}

static void choose(Props* v, int cmd) {
    if (v->pop_obj != v->sel.obj) return;
    GrObjType t;
    const int slot = (int)(gr_id_kind(v->pop_id) - KIND_OBJ0), prop = (int)gr_id_index(v->pop_id);
    void* o = obj_at(v, slot, &t);
    int n = 0;
    const GrProp* props = o ? gr_props(t, &n) : NULL;
    if (!o || prop >= n) return;
    GrProduction* P = gr_studio();
    P->error[0] = 0;
    if (t == GR_OBJ_TASK && !strcmp(props[prop].name, "scene")) {
        gr_animate_stop(gr_studio_animator(), P);
        gr_task_rescene(P, v->sel.obj, (GrObjId)cmd);
        return;
    }
    obj_set_num(v, slot, prop, (double)cmd);
    if (props[prop].type == GR_P_ID) gr_prod_resolve(P);
}

/* ---- Design elements: input ------------------------------------------------------------------------ */

static GrLayer* sel_layer(Props* v) {
    GrObjType t;
    void* o = obj_at(v, 0, &t);
    return o && t == GR_OBJ_LAYER ? (GrLayer*)o : NULL;
}

/* A colour property set (through its text, so it is told and recorded like any other change) */
static void set_color(Props* v, int slot, int prop, GrColor c) {
    wchar_t text[16];
    swprintf(text, 16, L"#%08X", c);
    obj_set_text(v, slot, prop, text);
}

static void recent_push(Props* v, GrColor c) {
    int k = 0;
    while (k < v->nrecent && v->recent[k] != c) k++;
    if (k == v->nrecent && v->nrecent < (int)GR_COUNT(v->recent)) v->nrecent++;
    if (k >= v->nrecent) k = v->nrecent - 1;
    memmove(&v->recent[1], &v->recent[0], sizeof(GrColor) * (size_t)k);
    v->recent[0] = c;
}

/* The picker closed: the colour it ended at is one of the recent ones */
static void pick_close(Props* v) {
    if (v->pick_prop < 0) return;
    GrObjType t;
    void* o = obj_at(v, v->pick_slot, &t);
    int n = 0;
    const GrProp* ps = o ? gr_props(t, &n) : NULL;
    if (o && v->pick_prop < n && ps[v->pick_prop].type == GR_P_COLOR) recent_push(v, color_of(o, &ps[v->pick_prop]));
    v->pick_prop = -1;
    v->pick_drag = 0;
}

static void pick_toggle(Props* v, int slot, int prop) {
    const bool same = v->pick_slot == slot && v->pick_prop == prop;
    pick_close(v);
    if (same) return;
    v->pick_slot = slot;
    v->pick_prop = prop;
    v->pick_was = 0x00ABCDEFu;               /* not a colour anyone has: worked out again */
    v->pick_s = 1.0f;
}

/* The picker's square or strips at (x, y) */
static void pick_at(Props* v, float x, float y) {
    GrObjType t;
    void* o = obj_at(v, v->pick_slot, &t);
    int n = 0;
    const GrProp* ps = o ? gr_props(t, &n) : NULL;
    if (!o || v->pick_prop < 0 || v->pick_prop >= n) return;
    const GrColor was = color_of(o, &ps[v->pick_prop]);
    const uint8_t a = (uint8_t)(was >> 24);
    GrColor c = was;
    if (v->pick_drag == 1) {
        const GrRectF S = v->r_pick[0];
        v->pick_s = GR_CLAMP((x - S.x) / fmaxf(1.0f, S.w), 0.0f, 1.0f);
        v->pick_v = GR_CLAMP(1.0f - (y - S.y) / fmaxf(1.0f, S.h), 0.0f, 1.0f);
        c = gr_color_of_hsv(v->pick_h, v->pick_s, v->pick_v, a ? a : 0xFF);
    } else if (v->pick_drag == 2) {
        const GrRectF H = v->r_pick[1];
        v->pick_h = GR_CLAMP((x - H.x) / fmaxf(1.0f, H.w), 0.0f, 0.9999f) * 360.0f;
        c = gr_color_of_hsv(v->pick_h, v->pick_s, v->pick_v, a ? a : 0xFF);
    } else if (v->pick_drag == 3) {
        const GrRectF A = v->r_pick[2];
        const float k = GR_CLAMP((x - A.x) / fmaxf(1.0f, A.w), 0.0f, 1.0f);
        c = (was & 0x00FFFFFFu) | ((uint32_t)lroundf(k * 255.0f) << 24);
    }
    if (c == was) return;
    v->pick_was = c;                          /* the HSV here is the truth: a grey keeps its hue */
    set_color(v, v->pick_slot, v->pick_prop, c);
}

/* The stop being dragged along (or off) its bar */
static void stop_at(Props* v, float x, float y) {
    GrLayer* l = sel_layer(v);
    if (!l || !v->stop_drag) return;
    const int which = (v->stop_drag - 1) >> 8, k = (v->stop_drag - 1) & 0xFF;
    GrPaint* pt = paint_of(l, which);
    const GrRectF B = v->r_gbar[which];
    const float reach = gr_px(&v->panel.ui, 36.0f);
    const bool off = pt->stops > 2 && (y > B.y + B.h + reach || y < B.y - reach);
    if (off != v->stop_off) { v->stop_off = off; gr_panel_damage_all(&v->panel); }
    if (off) return;
    const float t = GR_CLAMP((x - B.x) / fmaxf(1.0f, B.w), 0.0f, 1.0f);
    if (fabsf(pt->stop[k].at - t) < 1e-4f) return;
    const int nk = gr_paint_move_stop(pt, k, roundf(t * 1000.0f) / 1000.0f);
    v->stop_drag = (which << 8 | nk) + 1;
    v->stop_sel[which] = nk;
    gr_prod_touch(gr_studio(), GR_OBJ_LAYER, l->id);
}

/* A press on a design control; true if it was one */
static bool design_press(Props* v, uint32_t id, float x, float y, int clicks) {
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    GrProduction* P = gr_studio();
    GrLayer* l = sel_layer(v);
    int n = 0;
    const GrProp* ps = gr_props(GR_OBJ_LAYER, &n);
    if (kind == KIND_PICK && idx < 3) { v->pick_drag = (int)idx + 1; pick_at(v, x, y); return true; }
    if (kind == KIND_PICK && idx == 3) {
        GrObjType t;
        void* o = obj_at(v, v->pick_slot, &t);
        int m = 0;
        const GrProp* qs = o ? gr_props(t, &m) : NULL;
        wchar_t text[16];
        if (o && v->pick_prop >= 0 && v->pick_prop < m) { gr_color_text(color_of(o, &qs[v->pick_prop]), text, 16); obj_edit(v, ED_PICK, id, text, x); }
        return true;
    }
    if (kind == KIND_PICKREC) { if (idx < (uint32_t)v->nrecent && v->pick_prop >= 0) { v->pick_was = 0x00ABCDEFu; set_color(v, v->pick_slot, v->pick_prop, v->recent[idx]); } return true; }
    if (kind == KIND_OLABEL) {
        const int slot = (int)(idx >> 16), prop = (int)(idx & 0xFFFF);
        if (slot != 0 || !l || prop >= n) return true;
        /* the name of a layer's property: its expression, in its field */
        const wchar_t* b = gr_layer_bound(l, ps[prop].name);
        obj_edit(v, ED_BIND, gr_id(KIND_OBJ0, (uint32_t)prop), b && b[0] ? b : L"{}", x);
        if (!(b && b[0])) { v->ed.caret = 1; v->ed.anchor = 1; }
        return true;
    }
    if (kind == KIND_OBJ0 || kind == KIND_OBJ1) {
        const int slot = (int)(kind - KIND_OBJ0);
        GrObjType t;
        void* o = obj_at(v, slot, &t);
        int m = 0;
        const GrProp* qs = o ? gr_props(t, &m) : NULL;
        if (!o || (int)idx >= m) return false;
        const GrProp* pr = &qs[idx];
        const wchar_t* b = slot == 0 && l ? gr_layer_bound(l, pr->name) : NULL;
        if (b && b[0]) { obj_edit(v, ED_BIND, id, b, x); return true; }
        if (pr->type == GR_P_COLOR) { pick_toggle(v, slot, (int)idx); return true; }
        return false;
    }
    if (!l) return false;
    if (kind == KIND_OPAINT0 || kind == KIND_OPAINT1) {
        GrPaint* pt = paint_of(l, kind == KIND_OPAINT1);
        const GrPaintKind k = idx == 0 ? GR_PAINT_NONE : idx == 1 ? GR_PAINT_SOLID : pt->kind >= GR_PAINT_LINEAR ? (GrPaintKind)pt->kind : GR_PAINT_LINEAR;
        if (kind == KIND_OPAINT1 && k != GR_PAINT_NONE && l->stroke.width <= 0.0f) l->stroke.width = 4.0f;   /* a stroke turned on is seen */
        gr_paint_kind(pt, k);
        gr_prod_touch(P, GR_OBJ_LAYER, l->id);
        return true;
    }
    if (kind == KIND_OGRAD0 || kind == KIND_OGRAD1) {
        gr_paint_kind(paint_of(l, kind == KIND_OGRAD1), (GrPaintKind)(GR_PAINT_LINEAR + GR_MIN(idx, 3u)));
        gr_prod_touch(P, GR_OBJ_LAYER, l->id);
        return true;
    }
    if (kind == KIND_OGBAR && idx < 2) {
        GrPaint* pt = paint_of(l, (int)idx);
        const GrRectF B = v->r_gbar[idx];
        const int k = gr_paint_add_stop(pt, roundf(GR_CLAMP((x - B.x) / fmaxf(1.0f, B.w), 0.0f, 1.0f) * 1000.0f) / 1000.0f);
        if (k < 0) { swprintf(P->error, 160, L"A gradient has %d stops at most", GR_STOPS); return true; }
        v->stop_sel[idx] = k;
        v->stop_drag = ((int)idx << 8 | k) + 1;
        v->stop_off = false;
        gr_prod_touch(P, GR_OBJ_LAYER, l->id);
        return true;
    }
    if (kind == KIND_OSTOPH) {
        const int which = (int)(idx >> 8) & 1, k = (int)(idx & 0xFF);
        v->stop_sel[which] = k;
        v->stop_drag = (which << 8 | k) + 1;
        v->stop_off = false;
        /* the stop's colour picker follows the selection, if one is open on this paint */
        char nm[40];
        snprintf(nm, 40, "%s.stop%d.color", which ? "stroke" : "fill", k + 1);
        char pre[16];
        snprintf(pre, 16, "%s.stop", which ? "stroke" : "fill");
        if (v->pick_prop >= 0 && v->pick_slot == 0 && v->pick_prop < n && !strncmp(ps[v->pick_prop].name, pre, strlen(pre)) && strstr(ps[v->pick_prop].name, ".color")) { pick_close(v); pick_toggle(v, 0, lp_index(nm)); }
        gr_panel_damage_all(&v->panel);
        return true;
    }
    if (kind == KIND_OCORNERS) {
        const bool same = l->radius[0] == l->radius[1] && l->radius[1] == l->radius[2] && l->radius[2] == l->radius[3];
        if (same && clicks < 2) { v->odrag = id; v->odrag_x = x; v->odrag_from = l->radius[0]; v->odrag_moved = false; return true; }
        wchar_t text[80];
        swprintf(text, 80, L"%g %g %g %g", l->radius[0], l->radius[1], l->radius[2], l->radius[3]);
        obj_edit(v, ED_CORNERS, id, text, x);
        return true;
    }
    if (kind == KIND_OLPARAM) {
        if (idx < l->params.count) {
            wchar_t text[160];
            swprintf(text, 160, L"%ls = %ls", l->params.items[idx].name, l->params.items[idx].def);
            obj_edit(v, ED_LPARAM, id, text, x);
        }
        return true;                                        /* the button: on release */
    }
    if (kind == KIND_OBIND) {
        if (idx < l->binds.count) {
            wchar_t text[200];
            swprintf(text, 200, L"%hs = %ls", l->binds.items[idx].prop, l->binds.items[idx].expr);
            obj_edit(v, ED_NEW_BIND, id, text, x);
        }
        return true;
    }
    if (kind == KIND_OSTOPACT) return true;                 /* on release */
    return false;
}

static void corners_set(Props* v, GrLayer* l, const float r[4]) {
    static const char* const k[4] = { "radius.tl", "radius.tr", "radius.br", "radius.bl" };
    for (int i = 0; i < 4; ++i) {
        const int p = lp_index(k[i]);
        if (p >= 0 && l->radius[i] != r[i]) obj_set_num(v, 0, p, r[i]);
    }
}

/* A release on a design control; true if it was one */
static bool design_release(Props* v, uint32_t id, bool inside) {
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    GrProduction* P = gr_studio();
    GrLayer* l = sel_layer(v);
    if (v->pick_drag) { v->pick_drag = 0; return true; }
    if (v->stop_drag) {
        const int which = (v->stop_drag - 1) >> 8, k = (v->stop_drag - 1) & 0xFF;
        if (l && v->stop_off && gr_paint_remove_stop(paint_of(l, which), k)) {
            v->stop_sel[which] = GR_MAX(0, k - 1);
            gr_prod_touch(P, GR_OBJ_LAYER, l->id);
        }
        v->stop_drag = 0;
        v->stop_off = false;
        gr_panel_damage_all(&v->panel);
        return true;
    }
    if (v->odrag && gr_id_kind(v->odrag) == KIND_OCORNERS && id == v->odrag) {
        v->odrag = 0;
        if (!v->odrag_moved && inside && l) {
            wchar_t text[80];
            swprintf(text, 80, L"%g", l->radius[0]);
            obj_edit(v, ED_CORNERS, id, text, 0.0f);
        }
        return true;
    }
    if (!inside || !l) return false;
    if (kind == KIND_OSTOPACT) {
        GrPaint* pt = paint_of(l, (int)(idx >> 4) & 1);
        const int n = GR_CLAMP(pt->stops, 1, GR_STOPS);
        if ((idx & 15) == 0) {
            /* turned end for end */
            GrStop s[GR_STOPS];
            for (int i = 0; i < n; ++i) s[i] = (GrStop){ 1.0f - pt->stop[n - 1 - i].at, pt->stop[n - 1 - i].color };
            memcpy(pt->stop, s, sizeof(GrStop) * (size_t)n);
            int* sel = &v->stop_sel[(idx >> 4) & 1];
            *sel = n - 1 - *sel;
        } else {
            int* sel = &v->stop_sel[(idx >> 4) & 1];
            if (!gr_paint_remove_stop(pt, *sel)) { swprintf(P->error, 160, L"A gradient keeps two stops at least"); return true; }
            *sel = GR_MAX(0, *sel - 1);
        }
        gr_prod_touch(P, GR_OBJ_LAYER, l->id);
        return true;
    }
    if (kind == KIND_OLPARAM && idx == 0xFFFF) { obj_edit(v, ED_NEW_LPARAM, id, L"name = value", 0.0f); return true; }
    if (kind == KIND_OBIND && idx == 0xFFFF) { obj_edit(v, ED_NEW_BIND, id, L"text = {name}", 0.0f); return true; }
    if (kind == KIND_ODEL && (idx & 0x40000)) {
        const size_t i = idx & 0xFFFF;
        if (i < l->params.count) { wchar_t nm[32]; wcscpy(nm, l->params.items[i].name); gr_param_remove(P, GR_OBJ_LAYER, l->id, &l->params, nm); }
        return true;
    }
    if (kind == KIND_ODEL && (idx & 0x80000)) {
        const size_t i = idx & 0xFFFF;
        if (i < l->binds.count) { char pr[32]; strcpy(pr, l->binds.items[i].prop); gr_layer_bind(P, l, pr, NULL); }
        return true;
    }
    return false;
}

/* A design control dragged; true if it was one */
static bool design_drag(Props* v, uint32_t id, float x, float y) {
    if (v->pick_drag) { pick_at(v, x, y); return true; }
    if (v->stop_drag) { stop_at(v, x, y); return true; }
    if (v->odrag && gr_id_kind(v->odrag) == KIND_OCORNERS && id == v->odrag) {
        GrLayer* l = sel_layer(v);
        const float d = (x - v->odrag_x) / gr_px(&v->panel.ui, 1.0f);
        if (!l || (!v->odrag_moved && fabsf(d) < 3.0f)) return true;
        v->odrag_moved = true;
        const double k = GetKeyState(VK_SHIFT) < 0 ? 0.1 : GetKeyState(VK_CONTROL) < 0 ? 10.0 : 1.0;
        const float r = (float)fmax(0.0, round((v->odrag_from + d * k) * 10.0) / 10.0);
        const float all[4] = { r, r, r, r };
        corners_set(v, l, all);
        return true;
    }
    return false;
}

/* What a text typed into a design control does; true if it was one */
static bool design_commit(Props* v, int kind, uint32_t id, const wchar_t* t) {
    GrProduction* P = gr_studio();
    GrLayer* l = sel_layer(v);
    switch (kind) {
        case ED_PICK: {
            GrColor c;
            if (!gr_color_parse(t, &c)) { swprintf(P->error, 160, L"Not a colour: %.30ls (#RRGGBB, #AARRGGBB or #RGB)", t); return true; }
            if (v->pick_prop >= 0) { v->pick_was = 0x00ABCDEFu; set_color(v, v->pick_slot, v->pick_prop, c); }
            return true;
        }
        case ED_BIND: {
            if (!l) return true;
            int n = 0;
            const GrProp* ps = gr_props(GR_OBJ_LAYER, &n);
            const uint32_t prop = gr_id_index(id);
            if ((int)prop >= n) return true;
            wchar_t ex[120];
            /* a value with no braces is one expression */
            if (t[0] && !wcschr(t, L'{')) swprintf(ex, 120, L"{%ls}", t);
            else wcsncpy(ex, t, 119), ex[119] = 0;
            if (!wcscmp(ex, L"{}")) ex[0] = 0;
            gr_layer_bind(P, l, ps[prop].name, ex);
            return true;
        }
        case ED_NEW_BIND: {
            if (!l) return true;
            const wchar_t* eq = wcschr(t, L'=');
            if (!eq) { swprintf(P->error, 160, L"A binding is property = expression"); return true; }
            char prop[32];
            int n = 0;
            for (const wchar_t* c = t; c < eq && n < 31; ++c) if (*c != L' ') prop[n++] = (char)(*c < 128 ? *c : '_');
            prop[n] = 0;
            const wchar_t* ex = eq + 1;
            while (*ex == L' ') ex++;
            const uint32_t idx = gr_id_index(id);
            /* an existing one renamed: the old name unbound */
            if (idx < l->binds.count && strcmp(l->binds.items[idx].prop, prop)) { char old[32]; strcpy(old, l->binds.items[idx].prop); gr_layer_bind(P, l, old, NULL); }
            if (lp_index(prop) < 0) { swprintf(P->error, 160, L"No property is called %hs", prop); return true; }
            wchar_t e2[120];
            if (ex[0] && !wcschr(ex, L'{')) swprintf(e2, 120, L"{%ls}", ex);
            else wcsncpy(e2, ex, 119), e2[119] = 0;
            gr_layer_bind(P, l, prop, e2);
            return true;
        }
        case ED_LPARAM: case ED_NEW_LPARAM: {
            if (!l) return true;
            const wchar_t* s = t;
            while (*s == L' ' || *s == L'$' || *s == L'{') s++;
            const wchar_t* eq = wcschr(s, L'=');
            wchar_t name[32];
            int n = 0;
            for (const wchar_t* c = s; *c && c != eq && n < 31; ++c) if (*c != L' ' && *c != L'}') name[n++] = *c;
            name[n] = 0;
            if (!n) return true;
            const wchar_t* val = eq ? eq + 1 : L"";
            while (*val == L' ') val++;
            const uint32_t idx = gr_id_index(id);
            if (kind == ED_LPARAM && idx < l->params.count && wcscmp(l->params.items[idx].name, name)) {
                wchar_t old[32];
                wcscpy(old, l->params.items[idx].name);
                gr_param_remove(P, GR_OBJ_LAYER, l->id, &l->params, old);
            }
            gr_param_set(P, GR_OBJ_LAYER, l->id, &l->params, name, val);
            return true;
        }
        case ED_CORNERS: {
            if (!l) return true;
            float r[4];
            const int got = swscanf(t, L"%f %f %f %f", &r[0], &r[1], &r[2], &r[3]);
            if (got == 1) r[1] = r[2] = r[3] = r[0];
            else if (got != 4) { swprintf(P->error, 160, L"Corners: one number for all, or four (top left, top right, bottom right, bottom left)"); return true; }
            for (int i = 0; i < 4; ++i) r[i] = fmaxf(0.0f, r[i]);
            corners_set(v, l, r);
            return true;
        }
        default: return false;
    }
}

/* A press on the object editor; true if it was one of its controls */
static bool obj_press(Props* v, uint32_t id, float x, float y, int clicks) {
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    GrProduction* P = gr_studio();
    GrObjType t;
    if (v->ed_kind >= 0 && id == v->ed_id) { gr_textbox_click(&v->ed, &v->panel.ui, v->r_ed, x, false, clicks); gr_panel_damage(&v->panel, v->r_ed); return true; }
    obj_commit(v);
    if (kind >= KIND_OSEG && (int)(kind - KIND_OSEG) < v->nsegs) {
        /* a segmented choice: which property it was drawn for this frame, and the index which value */
        const uint16_t s = v->segs[kind - KIND_OSEG];
        obj_set_num(v, s >> 12, s & 0xFFF, (double)idx);
        return true;
    }
    /* a press on anything but the picker, a stop or a field closes the colour picker */
    if (v->pick_prop >= 0 && kind != KIND_PICK && kind != KIND_PICKREC && kind != KIND_OSTOPH && kind != KIND_OBJ0 && kind != KIND_OBJ1) { pick_close(v); gr_panel_damage_all(&v->panel); }
    if (design_press(v, id, x, y, clicks)) { gr_panel_damage_all(&v->panel); return true; }
    /* a press anywhere else closes the colour picker */
    if (v->pick_prop >= 0 && kind != KIND_PICK && kind != KIND_PICKREC) { pick_close(v); gr_panel_damage_all(&v->panel); }
    if (kind == KIND_OBJ0 || kind == KIND_OBJ1) {
        const int slot = (int)(kind - KIND_OBJ0);
        void* o = obj_at(v, slot, &t);
        int n = 0;
        const GrProp* props = o ? gr_props(t, &n) : NULL;
        if (!o || (int)idx >= n) return true;
        const GrProp* pr = &props[idx];
        wchar_t text[200];
        switch (pr->type) {
            case GR_P_BOOL: obj_set_num(v, slot, (int)idx, gr_prop_num(o, pr) != 0.0 ? 0.0 : 1.0); break;
            case GR_P_ENUM: case GR_P_ID: choose_open(v, id); break;
            default:
                if (numeric(pr) && clicks < 2) { v->odrag = id; v->odrag_x = x; v->odrag_from = gr_prop_num(o, pr); v->odrag_moved = false; break; }
                gr_prop_get(o, pr, text, 200);
                obj_edit(v, ED_PROP, id, text, x);
                break;
        }
        return true;
    }
    if (kind == KIND_OFIELD) {
        GrSource* s = (GrSource*)obj_at(v, (int)(idx >> 16), &t);
        if (s && t == GR_OBJ_SOURCE && (idx & 0xFFFF) < s->fields.count) obj_edit(v, ED_FIELD, id, s->fields.items[idx & 0xFFFF].value, x);
        return true;
    }
    if (kind == KIND_OPARAM || kind == KIND_OSTEP) {
        GrTask* tk = (GrTask*)obj_at(v, 0, &t);
        if (!tk || t != GR_OBJ_TASK) return true;
        wchar_t text[300];
        if (kind == KIND_OPARAM && idx < tk->params.count) { swprintf(text, 300, L"%ls = %ls", tk->params.items[idx].name, tk->params.items[idx].def); obj_edit(v, ED_PARAM, id, text, x); }
        if (kind == KIND_OSTEP && idx < tk->steps.count) { gr_step_text(&tk->steps.items[idx], text, 300); obj_edit(v, ED_STEP, id, text, x); }
        return true;
    }
    switch (id) {
        case HIT_OARGS: obj_edit(v, ED_ARGS, id, v->args, x); return true;
        case HIT_OADD_FIELD: case HIT_OADD_PARAM: case HIT_OADD_STEP: case HIT_ORUN: return true;    /* on release */
        default: break;
    }
    (void)P;
    return kind == KIND_ODEL;
}

static void obj_release(Props* v, uint32_t id, bool inside) {
    GrObjType t;
    GrProduction* P = gr_studio();
    if (design_release(v, id, inside)) { gr_panel_damage_all(&v->panel); return; }
    if (v->odrag && id == v->odrag) {
        /* A click without a drag: typed instead */
        const uint32_t d = v->odrag;
        v->odrag = 0;
        if (!v->odrag_moved && inside) {
            void* o = obj_at(v, (int)(gr_id_kind(d) - KIND_OBJ0), &t);
            int n = 0;
            const GrProp* props = o ? gr_props(t, &n) : NULL;
            if (o && (int)gr_id_index(d) < n) { wchar_t text[200]; gr_prop_get(o, &props[gr_id_index(d)], text, 200); obj_edit(v, ED_PROP, d, text, 0.0f); }
        }
        return;
    }
    if (!inside) return;
    if (gr_id_kind(id) == KIND_ODEL) {
        const uint32_t idx = gr_id_index(id);
        if (idx & 0x20000) {
            GrSource* s = (GrSource*)obj_at(v, (int)((idx >> 16) & 1), &t);
            const size_t i = idx & 0xFFFF;
            if (s && t == GR_OBJ_SOURCE && i < s->fields.count) { gr_vec_remove(&s->fields, i); gr_prod_touch(P, GR_OBJ_SOURCE, s->id); }
        } else {
            GrTask* tk = (GrTask*)obj_at(v, 0, &t);
            const size_t i = idx & 0xFFFF;
            if (!tk || t != GR_OBJ_TASK) return;
            if (idx & 0x10000) { if (i < tk->params.count) gr_vec_remove(&tk->params, i); }
            else if (i < tk->steps.count) gr_vec_remove(&tk->steps, i);
            gr_prod_touch(P, GR_OBJ_TASK, tk->id);
        }
        return;
    }
    switch (id) {
        case HIT_OADD_FIELD: obj_edit(v, ED_NEW_FIELD, id, L"key = text", 0.0f); break;
        case HIT_OADD_PARAM: obj_edit(v, ED_NEW_PARAM, id, L"name = default", 0.0f); break;
        case HIT_OADD_STEP:  obj_edit(v, ED_NEW_STEP, id, L"show | Scene/Layer |  | ", 0.0f); break;
        case HIT_ORUN:       obj_run(v); break;
        default: break;
    }
}

/* Scrubbing a number: a pixel a step, Shift a tenth of it, Ctrl ten */
static bool obj_drag(Props* v, uint32_t id, float x, float y) {
    if (v->ed_kind >= 0 && id == v->ed_id) { gr_textbox_drag(&v->ed, &v->panel.ui, v->r_ed, x); gr_panel_damage(&v->panel, v->r_ed); return true; }
    if (design_drag(v, id, x, y)) { gr_panel_damage_all(&v->panel); return true; }
    if (!v->odrag || id != v->odrag) return false;
    GrObjType t;
    const int slot = (int)(gr_id_kind(id) - KIND_OBJ0), prop = (int)gr_id_index(id);
    void* o = obj_at(v, slot, &t);
    int n = 0;
    const GrProp* props = o ? gr_props(t, &n) : NULL;
    if (!o || prop >= n) return true;
    const float d = (x - v->odrag_x) / gr_px(&v->panel.ui, 1.0f);
    if (!v->odrag_moved && fabsf(d) < 3.0f) return true;
    v->odrag_moved = true;
    const double k = GetKeyState(VK_SHIFT) < 0 ? 0.1 : GetKeyState(VK_CONTROL) < 0 ? 10.0 : 1.0;
    obj_set_num(v, slot, prop, v->odrag_from + d * scrub_step(&props[prop]) * k);
    return true;
}

static bool obj_wheel(Props* v, uint32_t hit, float dy) {
    const uint32_t kind = gr_id_kind(hit);
    if (kind != KIND_OBJ0 && kind != KIND_OBJ1) return false;
    GrObjType t;
    const int slot = (int)(kind - KIND_OBJ0), prop = (int)gr_id_index(hit);
    void* o = obj_at(v, slot, &t);
    int n = 0;
    const GrProp* props = o ? gr_props(t, &n) : NULL;
    if (!o || prop >= n) return false;
    const GrProp* pr = &props[prop];
    const double dir = dy < 0 ? 1.0 : -1.0;
    if (pr->type == GR_P_ENUM) { obj_set_num(v, slot, prop, fmod(gr_prop_num(o, pr) + dir + pr->count, (double)pr->count)); return true; }
    if (!numeric(pr)) return false;
    const double step = pr->type == GR_P_INT ? 1.0 : pr->hi > pr->lo ? fmax(0.01, (double)(pr->hi - pr->lo) / 100.0) : 1.0;
    obj_set_num(v, slot, prop, gr_prop_num(o, pr) + dir * step * (GetKeyState(VK_SHIFT) < 0 ? 10.0 : 1.0));
    return true;
}

static bool obj_key(Props* v, UINT vk, bool ctrl, bool shift) {
    if (v->ed_kind < 0) return false;
    if (vk == VK_RETURN) { obj_commit(v); return true; }
    if (vk == VK_ESCAPE) { v->ed_kind = -1; gr_panel_damage_all(&v->panel); return true; }
    bool moved = false;
    if (gr_textbox_key(&v->ed, vk, ctrl, shift, &moved) || moved) gr_panel_damage(&v->panel, v->r_ed);
    return vk != VK_TAB;
}

/* ---- The panel ----------------------------------------------------------------------------------- */

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Props* v = props_of(p);
    GrCanvas* c = ui->canvas;
    resolve(v);
    v->nsegs = v->ndrops = 0;
    const float pad = gr_px(ui, GR_PAD);
    GrFont* tf = font(ui, 600, 13.0f);
    GrFont* small = font(ui, 400, 10.5f);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (!tf || !small || !f) return;
    const bool file = v->sel.kind == GR_SEL_FILE && v->have_file;
    GrObjType ot = GR_OBJ_TYPES;
    void* obj = obj_at(v, 0, &ot);
    if (obj) {
        /* An object of the production: what it is, then every property of it (and a layer's source's) */
        const float hh = gr_px(ui, 52.0f);
        static const wchar_t* const kWhat[GR_OBJ_TYPES] = { L"Source", L"Scene", L"Layer", L"Bank", L"Task" };
        wchar_t sub[160];
        GrObjType st;
        const GrSource* src = ot == GR_OBJ_LAYER ? (const GrSource*)obj_at(v, 1, &st) : ot == GR_OBJ_SOURCE ? (const GrSource*)obj : NULL;
        const GrLayer* lay = ot == GR_OBJ_LAYER ? (const GrLayer*)obj : NULL;
        if (lay && lay->kind != GR_LK_SOURCE) {
            const GrScene* sc = gr_scene_get(gr_studio(), v->sel.scene);
            const GrScene* live = sc && sc->draft_of ? gr_scene_get(gr_studio(), sc->draft_of) : sc;
            swprintf(sub, 160, L"%ls in %ls%ls", gr_layer_kind_labels[GR_CLAMP(lay->kind, 0, GR_LK_KINDS - 1)], live ? live->name : L"?", sc && sc->draft_of ? L" \x00B7 preparing" : L"");
        } else if (ot == GR_OBJ_LAYER) {
            const GrScene* sc = gr_scene_get(gr_studio(), v->sel.scene);
            swprintf(sub, 160, L"Layer of %ls \x00B7 shows %ls", sc ? sc->name : L"?", src ? src->name : L"nothing");
        } else if (src) swprintf(sub, 160, L"Source \x00B7 %hs%ls", gr_src_kind_names[src->kind], src->kind == GR_SRC_DEVICE && !src->res ? (src->using_spare ? L" \x00B7 on its spare" : L" \x00B7 missing") : L"");
        else if (ot == GR_OBJ_SCENE) { const GrScene* sc = (const GrScene*)obj; swprintf(sub, 160, L"Scene \x00B7 %d \x00D7 %d \x00B7 %zu layer%ls", sc->w, sc->h, sc->layers.count, sc->layers.count == 1 ? L"" : L"s"); }
        else if (ot == GR_OBJ_TASK) { const GrTask* tk = (const GrTask*)obj; swprintf(sub, 160, L"Task \x00B7 %zu step%ls%ls", tk->steps.count, tk->steps.count == 1 ? L"" : L"s", gr_studio_recording() == tk->id ? L" \x00B7 recording" : L""); }
        else swprintf(sub, 160, L"%ls", kWhat[ot]);
        static const GrIconId kKindIcon[GR_LK_KINDS] = { GR_ICON_WINDOW, GR_ICON_RECT, GR_ICON_ELLIPSE, GR_ICON_POLYGON, GR_ICON_STAR, GR_ICON_POLYGON, GR_ICON_TEXT, GR_ICON_GROUP };
        const GrIconId icon = lay && lay->kind != GR_LK_SOURCE ? kKindIcon[GR_CLAMP(lay->kind, 0, GR_LK_KINDS - 1)] :
                              ot == GR_OBJ_TASK ? GR_ICON_PLAY : ot == GR_OBJ_SCENE ? GR_ICON_MONITOR : src && src->kind == GR_SRC_DEVICE ? GR_ICON_CAMERA : src && src->kind == GR_SRC_FILE ? GR_ICON_FILE_VIDEO : GR_ICON_WINDOW;
        const float is = gr_px(ui, 28.0f);
        gr_canvas_rect(c, (GrRectF){ body.x + pad, body.y + (hh - is) * 0.5f, is, is }, GR_C_FIELD, gr_px(ui, 6.0f));
        gr_draw_icon(ui, icon, (GrRectF){ body.x + pad, body.y + (hh - is) * 0.5f, is, is }, 12.0f, GR_C_ACCENT_HI);
        const float tx = body.x + pad + is + gr_px(ui, 10.0f), tw = body.w - (tx - body.x) - pad;
        gr_text(c, tf, tx, roundf(body.y + hh * 0.5f - gr_px(ui, 3.0f)), obj_name(ot, obj), GR_C_TEXT, tw);
        gr_text(c, small, tx, roundf(body.y + hh * 0.5f + gr_px(ui, 12.0f)), sub, GR_C_TEXT_FAINT, tw);
        v->view = (GrRectF){ body.x, body.y + hh, body.w, fmaxf(0.0f, body.h - hh) };
        const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(v->view));
        v->scroll.view = v->view.h;
        v->scroll.content = draw_object(v, ui, v->view);
        gr_scroll_clamp(&v->scroll);
        gr_canvas_clip(c, outer);
        gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, v->view);
        gr_popup_draw(&v->pop, ui, p, body);
        return;
    }
    if (!v->have_res && !file) {
        v->view = (GrRectF){ 0 };
        const wchar_t* s = v->sel.kind == GR_SEL_NONE ? L"Nothing selected" : L"It isn't there any more";
        gr_text(c, f, body.x + pad, roundf(body.y + gr_px(ui, 26.0f)), s, GR_C_TEXT_DIM, body.w - pad * 2.0f);
        gr_text(c, small, body.x + pad, roundf(body.y + gr_px(ui, 44.0f)), L"Select a scene, a layer, a task, a device or a file to see everything about it here", GR_C_TEXT_FAINT, body.w - pad * 2.0f);
        return;
    }
    /* The header: what it is, fixed above the sections */
    const float hh = gr_px(ui, 52.0f);
    const wchar_t* title = file ? (wcsrchr(v->sel.path, L'\\') ? wcsrchr(v->sel.path, L'\\') + 1 : v->sel.path) : v->bus >= 0 ? v->info.cfg.name : v->res.name;
    wchar_t sub[160];
    if (file) wcscpy(sub, (v->fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? L"Folder" : L"File");
    else if (v->bus >= 0) swprintf(sub, 160, L"Greedy bus %d \x00B7 %u in \x00B7 %u out \x00B7 %d program%ls", v->bus + 1, v->info.cfg.in_ch, v->info.cfg.out_ch,
                                   v->info.clients, v->info.clients == 1 ? L"" : L"s");
    else swprintf(sub, 160, L"%ls%ls%ls", kind_name(v->res.kind), v->res.detail[0] ? L" \x00B7 " : L"", v->res.detail);
    const GrIconId icon = file ? ((v->fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? GR_ICON_FOLDER : GR_ICON_FILE) : kind_icon(v->res.kind);
    const float is = gr_px(ui, 28.0f);
    gr_canvas_rect(c, (GrRectF){ body.x + pad, body.y + (hh - is) * 0.5f, is, is }, GR_C_FIELD, gr_px(ui, 6.0f));
    gr_draw_icon(ui, icon, (GrRectF){ body.x + pad, body.y + (hh - is) * 0.5f, is, is }, 12.0f, v->bus >= 0 ? GR_C_ACCENT_HI : GR_C_TEXT_DIM);
    const float tx = body.x + pad + is + gr_px(ui, 10.0f), tw = body.w - (tx - body.x) - pad;
    gr_text(c, tf, tx, roundf(body.y + hh * 0.5f - gr_px(ui, 3.0f)), title, GR_C_TEXT, tw);
    gr_text(c, small, tx, roundf(body.y + hh * 0.5f + gr_px(ui, 12.0f)), sub, GR_C_TEXT_FAINT, tw);
    /* The sections, scrolling */
    v->view = (GrRectF){ body.x, body.y + hh, body.w, fmaxf(0.0f, body.h - hh) };
    const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(v->view));
    v->scroll.view = v->view.h;
    v->scroll.content = file ? draw_file(v, ui, v->view) : v->bus >= 0 ? draw_bus(v, ui, v->view) : draw_details(v, ui, v->view);
    gr_scroll_clamp(&v->scroll);
    gr_canvas_clip(c, outer);
    gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, v->view);
}

/* Meters and programs about 30 times a second, the service's load once a second, while a bus shows */
static void on_meter(void* ctx, const GrEvent* e) {
    (void)e;
    Props* v = (Props*)ctx;
    if (v->bus < 0 || !v->panel.shown) return;
    static float in[GR_BUS_CH_MAX], out[GR_BUS_CH_MAX];
    const int n = gr_bus_meters((uint32_t)v->bus, in, GR_BUS_CH_MAX, out, GR_BUS_CH_MAX);
    for (int i = 0; i < n; ++i) {
        v->m_in[i] = fmaxf(in[i], v->m_in[i] * 0.8f);
        v->m_out[i] = fmaxf(out[i], v->m_out[i] * 0.8f);
    }
    GrBusClientInfo now[GR_BUS_CLIENTS];
    const int np = GR_MIN(gr_bus_clients((uint32_t)v->bus, now, GR_BUS_CLIENTS), GR_BUS_CLIENTS);   /* once: it reads and lowers the meters */
    for (int i = 0; i < np; ++i) {
        const float prev = i < v->nprogs && v->progs[i].slot == now[i].slot ? v->m_prog[i] : 0.0f;
        v->m_prog[i] = fmaxf(now[i].peak, prev * 0.8f);
    }
    memcpy(v->progs, now, (size_t)np * sizeof now[0]);
    v->nprogs = np;
    if (++v->ticks >= 30) { v->ticks = 0; gr_buses_load(&v->load); }
    gr_bus_get((uint32_t)v->bus, &v->info);
    gr_panel_damage(&v->panel, v->view);
}

static void on_change(void* ctx, const GrEvent* e) {
    (void)e;
    Props* v = (Props*)ctx;
    if (v->panel.shown) gr_panel_damage_all(&v->panel);
}

/* The production changed: redrawn when it shows a part of it (not while a text is typed into: it would be lost) */
static void on_studio(void* ctx, const GrEvent* e) {
    (void)e;
    Props* v = (Props*)ctx;
    if (v->panel.shown && v->sel.kind == GR_SEL_OBJECT) gr_panel_damage_all(&v->panel);
}

static void fold(Props* v, int sec) {
    v->folded[sec] = !v->folded[sec];
    char key[48];
    snprintf(key, sizeof key, "props.folded.%s", kSecKey[sec]);
    gr_put_bool(key, v->folded[sec]);
    gr_panel_damage_all(&v->panel);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)ctrl;
    Props* v = props_of(p);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) choose(v, cmd); gr_panel_damage_all(p); return; }
    if (id != HIT_NAME && v->naming) commit_name(v);
    if (id != HIT_APP && v->adding) { v->adding = false; gr_panel_damage(p, v->r_app); }
    if (gr_id_kind(id) == KIND_FOLD) { obj_commit(v); fold(v, (int)gr_id_index(id)); return; }
    if (v->sel.kind == GR_SEL_OBJECT && id != HIT_SCROLL) { obj_press(v, id, x, y, clicks); return; }
    if (id == HIT_SCROLL) { gr_scroll_press(&v->scroll, &p->ui, v->view, y); gr_panel_damage(p, v->view); return; }
    if (v->bus < 0) return;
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
    if (is_stepper(id)) {
        const uint32_t base = id - (id - HIT_IN) % 10, part = (id - HIT_IN) % 10;
        if (part == 0) { v->dragging = base; v->drag_x = x; v->drag_from = v->drag_val = step_value(&cfg, base); return; }
        if (part <= 2) { step_set(&cfg, base, step_next(base, step_value(&cfg, base), part == 2 ? 1 : -1)); apply(v, &cfg); }
        return;
    }
    switch (id) {
        case HIT_NAME: v->naming = true; gr_textbox_click(&v->name, &p->ui, v->r_name, x, shift, clicks); gr_panel_damage(p, v->r_name); break;
        case HIT_APP:  v->adding = true; gr_textbox_click(&v->app, &p->ui, v->r_app, x, shift, clicks); gr_panel_damage(p, v->r_app); break;
        case HIT_CONVERT: cfg.rate_policy = cfg.rate_policy == GR_BUS_RATE_ANY ? GR_BUS_RATE_BUS : GR_BUS_RATE_ANY; apply(v, &cfg); break;
    }
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)x; (void)y;
    Props* v = props_of(p);
    if (v->sel.kind == GR_SEL_OBJECT) { obj_release(v, id, inside); return; }
    if (id == HIT_REGISTER && inside) { gr_cmd_run_name("asio.bus.register", 0); gr_panel_damage(p, v->view); }
    if (id == HIT_REMOVE && inside && v->bus >= 0) { const int bus = v->bus; v->bus = -1; gr_cmd_run_name("asio.bus.remove", bus); gr_select_clear(); gr_panel_damage_all(p); }
    if (v->dragging && id == v->dragging) {       /* scrubbed: applied once, on letting go (each change may reset programs) */
        GrBusConfig cfg = v->info.cfg;
        if (v->drag_val != v->drag_from) { step_set(&cfg, v->dragging, v->drag_val); apply(v, &cfg); }
        v->dragging = 0;
        gr_panel_damage(p, v->view);
    }
}

static void context(GrPanel* p, uint32_t id, float x, float y) { (void)id; (void)x; (void)y; gr_popup_close(&props_of(p)->pop); gr_panel_damage_all(p); }

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    Props* v = props_of(p);
    if (v->sel.kind == GR_SEL_OBJECT && obj_drag(v, id, x, y)) return;
    if (id == HIT_NAME) { gr_textbox_drag(&v->name, &p->ui, v->r_name, x); gr_panel_damage(p, v->r_name); }
    else if (id == HIT_APP) { gr_textbox_drag(&v->app, &p->ui, v->r_app, x); gr_panel_damage(p, v->r_app); }
    else if (id == HIT_SCROLL && gr_scroll_drag(&v->scroll, &p->ui, v->view, y)) gr_panel_damage(p, v->view);
    else if (v->dragging && id == v->dragging) {
        /* Scrubbing: doubles every 60 pixels for counts, one step per 24 pixels through lists */
        const float d = (x - v->drag_x) / gr_px(&p->ui, 1.0f);
        uint32_t nv = v->drag_from;
        if (id == HIT_BUF || id == HIT_RATE) { const int steps = (int)(d / 24.0f); for (int i = 0; i < abs(steps); ++i) nv = step_next(id, nv, steps > 0 ? 1 : -1); }
        else nv = (uint32_t)fmax(0.0, round((double)GR_MAX(v->drag_from, 1u) * pow(2.0, d / 60.0)) - (v->drag_from ? 0.0 : 1.0));
        GrBusConfig tmp = v->info.cfg;
        step_set(&tmp, id, nv);
        nv = step_value(&tmp, id);
        if (nv != v->drag_val) { v->drag_val = nv; gr_panel_damage(p, v->view); }
    }
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    Props* v = props_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    if (!gr_rectf_has(v->view, x, y)) return false;
    /* On a stepper the wheel steps it; elsewhere it scrolls */
    const uint32_t hit = gr_hit_at(p, x, y, NULL);
    if (v->sel.kind == GR_SEL_OBJECT && obj_wheel(v, hit, dy)) return true;
    if (v->bus >= 0 && is_stepper(hit)) {
        const uint32_t base = hit - (hit - HIT_IN) % 10;
        GrBusConfig cfg = v->info.cfg;
        step_set(&cfg, base, step_next(base, step_value(&cfg, base), dy < 0 ? 1 : -1));
        apply(v, &cfg);
        return true;
    }
    if (gr_scroll_by(&v->scroll, dy)) gr_panel_damage(p, v->view);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    Props* v = props_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (obj_key(v, vk, ctrl, shift)) return true;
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
        if (vk == VK_ESCAPE) { v->adding = false; gr_textbox_set(&v->app, L""); gr_panel_damage(p, v->view); return true; }
        bool moved = false;
        if (gr_textbox_key(&v->app, vk, ctrl, shift, &moved) || moved) { gr_panel_damage(p, v->r_app); return true; }
        return vk != VK_TAB;
    }
    if (v->naming) {
        if (vk == VK_RETURN) { commit_name(v); gr_panel_damage_all(p); return true; }
        if (vk == VK_ESCAPE) { v->naming = false; gr_textbox_set(&v->name, v->info.cfg.name); gr_panel_damage(p, v->view); return true; }
        bool moved = false;
        if (gr_textbox_key(&v->name, vk, ctrl, shift, &moved) || moved) { gr_panel_damage(p, v->r_name); return true; }
        return vk != VK_TAB;
    }
    return false;
}

static bool chr(GrPanel* p, wchar_t c) {
    Props* v = props_of(p);
    if (v->ed_kind >= 0) { if (gr_textbox_char(&v->ed, c)) gr_panel_damage(p, v->r_ed); return c >= 32; }
    if (v->naming) { if (gr_textbox_char(&v->name, c)) gr_panel_damage(p, v->r_name); return c >= 32; }
    if (v->adding) { if (c != L'\\' && c != L'/' && gr_textbox_char(&v->app, c)) gr_panel_damage(p, v->r_app); return c >= 32; }
    return false;
}

static void visible(GrPanel* p, bool on) { Props* v = props_of(p); watch(v, on && v->bus >= 0); }

GrPanel* gr_props_panel_create(void) {
    Props* v = (Props*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->pick_prop = -1;
    v->bus = -1;
    v->seq = UINT32_MAX;
    char k[48];
    for (int s = 0; s < PS_COUNT; ++s) { snprintf(k, sizeof k, "props.folded.%s", kSecKey[s]); v->folded[s] = gr_set_bool(k, false); }
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_change, v);
    v->sub_res = gr_event_subscribe(GR_EV_RESOURCE, on_change, v);
    v->sub_meter = gr_event_subscribe(gr_buses_topic(), on_meter, v);
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_files = gr_event_subscribe(gr_fexist_topic(), on_change, v);
    v->ed_kind = -1;
    GrPanel* p = &v->panel;
    p->id = "props";
    p->title = L"Properties";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->release = release;
    p->drag = drag;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->visible = visible;
    p->context = context;
    return p;
}

void gr_props_panel_destroy(GrPanel* p) {
    if (!p) return;
    Props* v = props_of(p);
    gr_event_unsubscribe(v->sub_sel);
    gr_event_unsubscribe(v->sub_res);
    gr_event_unsubscribe(v->sub_meter);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_files);
    watch(v, false);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
