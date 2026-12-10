#include "ui/gr_props_panel.h"
#include "asio/gr_buses.h"
#include "base/gr_cmd.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_fexist.h"
#include "base/gr_res.h"
#include "base/gr_select.h"
#include "base/gr_settings.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_SCROLL = 1, HIT_NAME, HIT_REMOVE, HIT_REGISTER, HIT_CONVERT, HIT_APP,
       HIT_OARGS, HIT_ORUN, HIT_OADD_FIELD, HIT_OADD_PARAM, HIT_OADD_STEP,
       HIT_IN = 100, HIT_OUT = 110, HIT_MAXP = 120, HIT_BUF = 130, HIT_RATE = 140, HIT_DELAY = 150 };   /* steppers: id, id+1 (-), id+2 (+) */
enum { KIND_FOLD = 1, KIND_PROGS, KIND_FMT, KIND_BUFMODE, KIND_NAMES, KIND_TIMING, KIND_PRIO, KIND_ACCESS, KIND_APP,
       KIND_OBJ0, KIND_OBJ1, KIND_OFIELD, KIND_OPARAM, KIND_OSTEP, KIND_ODEL, KIND_OTIP = 48, KIND_OSEG = 64 /* + slot * OBJ_PROPS + property */ };
#define OBJ_PROPS 48                                   /* properties of one type at most */
enum { ED_PROP, ED_FIELD, ED_NEW_FIELD, ED_PARAM, ED_NEW_PARAM, ED_STEP, ED_NEW_STEP, ED_ARGS };   /* what the text box edits */
enum { PS_BUS, PS_CHANNELS, PS_ACCESS, PS_FORMAT, PS_TIMING, PS_PROGRAMS, PS_LEVELS, PS_TRANSPORT, PS_DETAILS, PS_FILE,
       PS_LAYER, PS_SOURCE, PS_SCENE, PS_BANK, PS_TASK, PS_FIELDS, PS_PARAMS, PS_STEPS, PS_RUN, PS_COUNT };
static const char* const kSecKey[PS_COUNT] = { "bus", "channels", "access", "format", "timing", "programs", "levels", "transport", "details", "file",
                                                 "layer", "source", "scene", "bank", "task", "fields", "params", "steps", "run" };
static const wchar_t* const kSecTitle[PS_COUNT] = { L"BUS", L"CHANNELS", L"ACCESS", L"FORMAT", L"TIMING AND LATENCY", L"OPEN NOW",
                                                L"LEVELS", L"TRANSPORT", L"DETAILS", L"FILE",
                                                L"LAYER", L"SOURCE", L"SCENE", L"BANK", L"TASK", L"TITLE FIELDS", L"PARAMETERS", L"STEPS", L"RUN" };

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
} Props;

static Props* props_of(GrPanel* p) { return (Props*)p->ctx; }
static void obj_commit(Props* v);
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
        commit_name(v);
        if (v->ed_kind >= 0) obj_commit(v);
        v->odrag = 0;
        v->adding = false;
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
        { "program", L"Program (PGM)\nThe scene on air now: what the audience sees and hears" },
        { "preview", L"Preview (PVW)\nThe scene ready to go on air next: Cut or Auto swaps it with Program" },
        { "trans", L"Transition\nHow Auto takes Preview to air: cut, mix, dip through a colour, wipe or stinger" },
        { "trans_ms", L"Duration\nHow long Auto's transition takes, in milliseconds" },
        { "dip", L"Dip colour\nThe colour a dip transition passes through" },
        { "stinger", L"Stinger\nThe animation played over a stinger transition" },
        { "in_ms", L"In\nWhere playback starts in the file" }, { "out_ms", L"Out\nWhere playback ends in the file" },
        { "replay_of", L"Replays\nThe source this replay records continuously" }, { "replay_secs", L"Kept\nSeconds of that source kept ready to replay" },
        { "replay_speed", L"Speed\nReplay speed: 0.5 is half speed" }, { "play_mark", L"Playing mark\nWhich marked moment plays" },
        { "auto_spare", L"Auto spare\nSwitches to the spare by itself when this source fails" },
        { "using_spare", L"Using spare\nThe spare is on now in place of this source" },
        { "grade", L"Processing\nThe source's picture processing (curves, hue, levels): edited in Video Processing" },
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
static void obj_field(Props* v, GrUi* ui, uint32_t id, GrRectF r, const wchar_t* text, bool scrub, GrColor swatch) {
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
        const float s = r.h - gr_px(ui, 10.0f);
        gr_canvas_frame(c, (GrRectF){ tx, r.y + gr_px(ui, 5.0f), s, s }, swatch, gr_px(ui, 3.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_RGBA(0xFFFFFF, 0x30));
        tx += s + gr_px(ui, 6.0f);
    }
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (f) gr_text(c, f, tx, roundf(r.y + r.h * 0.5f + gr_font_cap(f) * 0.5f), text, GR_C_TEXT, r.x + r.w - tx - gr_px(ui, 6.0f));
    if (scrub) {   /* the scrub marks: a value that can be dragged */
        const float mx = r.x + r.w - gr_px(ui, 8.0f), my = r.y + r.h * 0.5f;
        gr_canvas_rect(c, (GrRectF){ mx - gr_px(ui, 1.0f), my - gr_px(ui, 4.0f), gr_px(ui, 1.0f), gr_px(ui, 8.0f) }, GR_C_TEXT_FAINT, 0.0f);
        gr_canvas_rect(c, (GrRectF){ mx - gr_px(ui, 4.0f), my - gr_px(ui, 4.0f), gr_px(ui, 1.0f), gr_px(ui, 8.0f) }, GR_C_TEXT_FAINT, 0.0f);
    }
    gr_hit_add(p, id, r, scrub ? GR_CURSOR_SIZEWE : GR_CURSOR_IBEAM);
}

static float obj_props(Props* v, GrUi* ui, float x, float y, float w, int slot, GrObjType t, void* o) {
    GrPanel* p = &v->panel;
    int n = 0;
    const GrProp* props = gr_props(t, &n);
    const float rh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 5.0f);
    wchar_t text[200];
    for (int i = 0; i < n && i < OBJ_PROPS; ++i) {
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
        }
        if (t == GR_OBJ_BANK && (!strcmp(pr->name, "running") || !strcmp(pr->name, "manual") || !strcmp(pr->name, "pos") || !strcmp(pr->name, "from") || !strcmp(pr->name, "to"))) continue;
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
        const GrRectF r = obj_row(ui, x, y, w, label);
        const uint32_t id = gr_id(KIND_OBJ0 + (uint32_t)slot, (uint32_t)i);
        const wchar_t* tip = prop_tip(pr->name);
        if (tip) { gr_hit_add(p, gr_id(KIND_OTIP, (uint32_t)(slot * OBJ_PROPS + i)), (GrRectF){ x, r.y, r.x - x, r.h }, GR_CURSOR_ARROW); gr_hit_tip(p, tip); }
        switch (pr->type) {
            case GR_P_BOOL: {
                const bool on = gr_prop_num(o, pr) != 0.0;
                gr_switch_row(ui, p, id, (GrRectF){ r.x, r.y, r.w, r.h }, on ? L"On" : L"Off", on, true);
                break;
            }
            case GR_P_ENUM:
                if (pr->count <= 4 && r.w >= gr_px(ui, 52.0f) * (float)pr->count) {
                    const wchar_t* names[4];
                    wchar_t buf[4][24];
                    for (int k = 0; k < pr->count; ++k) { swprintf(buf[k], 24, L"%hs", pr->names[k]); buf[k][0] = (wchar_t)towupper(buf[k][0]); names[k] = buf[k]; }
                    gr_segmented(ui, p, KIND_OSEG + (uint32_t)slot * OBJ_PROPS + (uint32_t)i, r, names, pr->count, (int)gr_prop_num(o, pr), true);
                } else {
                    /* Many choices: a click steps through them, the wheel both ways */
                    gr_prop_get(o, pr, text, 200);
                    wcscat(text, L"  \x25BE");
                    obj_field(v, ui, id, r, text, false, 0);
                }
                break;
            case GR_P_COLOR:
                gr_prop_get(o, pr, text, 200);
                obj_field(v, ui, id, r, text, false, (GrColor)gr_prop_num(o, pr) | 0xFF000000u);
                break;
            case GR_P_ID:
                id_text((uint32_t)gr_prop_num(o, pr), text, 200);
                obj_field(v, ui, id, r, text, false, 0);
                break;
            default: {
                gr_prop_get(o, pr, text, 200);
                if (pr->type == GR_P_TIME || !strcmp(pr->name + (strlen(pr->name) > 3 ? strlen(pr->name) - 3 : 0), "_ms")) wcscat(text, L" ms");
                else if (!strcmp(pr->name, "rot")) wcscat(text, L"\x00B0");
                else if (!strcmp(pr->name, "gain_db") || !strcmp(pr->name, "key_tol")) wcscat(text, !strcmp(pr->name, "gain_db") ? L" dB" : L"");
                obj_field(v, ui, id, r, text, numeric(pr), 0);
                break;
            }
        }
        y += rh + gap;
    }
    return y;
}

/* A list row with a remove button at the right */
static void obj_line(Props* v, GrUi* ui, float x, float y, float w, uint32_t id, uint32_t del, const wchar_t* text) {
    const float rh = gr_px(ui, GR_CONTROL_H), bw = gr_px(ui, 22.0f);
    obj_field(v, ui, id, (GrRectF){ x, y, w - bw - gr_px(ui, 4.0f), rh }, text, false, 0);
    gr_icon_button(ui, &v->panel, del, (GrRectF){ x + w - bw, y + (rh - bw) * 0.5f, bw, bw }, GR_ICON_CLOSE, false);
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
        if (section(v, ui, E.x, E.w, &y, kSec[t])) {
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
                y += rh + gap;
                note(ui, x, &y, w, L"action | target | property | value", GR_C_TEXT_FAINT);
                swprintf(text, 300, L"Actions: preview program cut auto tbar show hide toggle set field spare mark replay wait run");
                note(ui, x, &y, w, text, GR_C_TEXT_FAINT);
            }
            if (section(v, ui, E.x, E.w, &y, PS_RUN)) {
                const GrRectF r = obj_row(ui, x, y, w, L"Arguments");
                obj_field(v, ui, HIT_OARGS, r, v->args[0] ? v->args : L"(the defaults)", false, 0);
                y += rh + gap;
                gr_button(ui, p, HIT_ORUN, (GrRectF){ x, y, gr_button_width(ui, L"Run now", GR_ICON_PLAY), rh }, L"Run now", GR_ICON_PLAY, true, tk->steps.count > 0);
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
        default: break;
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
    gr_task_run(gr_studio(), tk->id, (const wchar_t* const*)args, n, gr_now());
}

/* A press on the object editor; true if it was one of its controls */
static bool obj_press(Props* v, uint32_t id, float x, int clicks) {
    const uint32_t kind = gr_id_kind(id), idx = gr_id_index(id);
    GrProduction* P = gr_studio();
    GrObjType t;
    if (v->ed_kind >= 0 && id == v->ed_id) { gr_textbox_click(&v->ed, &v->panel.ui, v->r_ed, x, false, clicks); gr_panel_damage(&v->panel, v->r_ed); return true; }
    obj_commit(v);
    if (kind >= KIND_OSEG && kind < KIND_OSEG + 2u * OBJ_PROPS) {
        /* a segmented choice: kind encodes which property, the index which value */
        const int slot = (int)((kind - KIND_OSEG) / OBJ_PROPS), prop = (int)((kind - KIND_OSEG) % OBJ_PROPS);
        obj_set_num(v, slot, prop, (double)idx);
        return true;
    }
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
            case GR_P_ENUM: obj_set_num(v, slot, (int)idx, fmod(gr_prop_num(o, pr) + 1.0, (double)pr->count)); break;
            case GR_P_ID: id_text((uint32_t)gr_prop_num(o, pr), text, 200); obj_edit(v, ED_PROP, id, text, x); break;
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
static bool obj_drag(Props* v, uint32_t id, float x) {
    if (v->ed_kind >= 0 && id == v->ed_id) { gr_textbox_drag(&v->ed, &v->panel.ui, v->r_ed, x); gr_panel_damage(&v->panel, v->r_ed); return true; }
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
        if (ot == GR_OBJ_LAYER) {
            const GrScene* sc = gr_scene_get(gr_studio(), v->sel.scene);
            swprintf(sub, 160, L"Layer of %ls \x00B7 shows %ls", sc ? sc->name : L"?", src ? src->name : L"nothing");
        } else if (src) swprintf(sub, 160, L"Source \x00B7 %hs%ls", gr_src_kind_names[src->kind], src->kind == GR_SRC_DEVICE && !src->res ? (src->using_spare ? L" \x00B7 on its spare" : L" \x00B7 missing") : L"");
        else if (ot == GR_OBJ_SCENE) { const GrScene* sc = (const GrScene*)obj; swprintf(sub, 160, L"Scene \x00B7 %d \x00D7 %d \x00B7 %zu layer%ls", sc->w, sc->h, sc->layers.count, sc->layers.count == 1 ? L"" : L"s"); }
        else if (ot == GR_OBJ_TASK) { const GrTask* tk = (const GrTask*)obj; swprintf(sub, 160, L"Task \x00B7 %zu step%ls%ls", tk->steps.count, tk->steps.count == 1 ? L"" : L"s", gr_studio_recording() == tk->id ? L" \x00B7 recording" : L""); }
        else swprintf(sub, 160, L"%ls", kWhat[ot]);
        const GrIconId icon = ot == GR_OBJ_TASK ? GR_ICON_PLAY : ot == GR_OBJ_SCENE ? GR_ICON_MONITOR : src && src->kind == GR_SRC_DEVICE ? GR_ICON_CAMERA : src && src->kind == GR_SRC_FILE ? GR_ICON_FILE_VIDEO : GR_ICON_WINDOW;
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
        return;
    }
    if (!v->have_res && !file) {
        v->view = (GrRectF){ 0 };
        const wchar_t* s = v->sel.kind == GR_SEL_NONE ? L"Nothing selected" : L"It isn't there any more";
        gr_text(c, f, body.x + pad, roundf(body.y + gr_px(ui, 26.0f)), s, GR_C_TEXT_DIM, body.w - pad * 2.0f);
        gr_text(c, small, body.x + pad, roundf(body.y + gr_px(ui, 44.0f)), L"Select a bus, a device or a file to see everything about it here", GR_C_TEXT_FAINT, body.w - pad * 2.0f);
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
    if (id != HIT_NAME && v->naming) commit_name(v);
    if (id != HIT_APP && v->adding) { v->adding = false; gr_panel_damage(p, v->r_app); }
    if (gr_id_kind(id) == KIND_FOLD) { obj_commit(v); fold(v, (int)gr_id_index(id)); return; }
    if (v->sel.kind == GR_SEL_OBJECT && id != HIT_SCROLL) { obj_press(v, id, x, clicks); return; }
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

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    Props* v = props_of(p);
    if (v->sel.kind == GR_SEL_OBJECT && obj_drag(v, id, x)) return;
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
    gr_panel_free(p);
    free(v);
}
