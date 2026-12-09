#include "ui/gr_props_panel.h"
#include "asio/gr_buses.h"
#include "base/gr_cmd.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_res.h"
#include "base/gr_select.h"
#include "base/gr_settings.h"
#include "ui/gr_controls.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_SCROLL = 1, HIT_NAME, HIT_REMOVE, HIT_REGISTER, HIT_CONVERT, HIT_APP,
       HIT_IN = 100, HIT_OUT = 110, HIT_MAXP = 120, HIT_BUF = 130, HIT_RATE = 140, HIT_DELAY = 150 };   /* steppers: id, id+1 (-), id+2 (+) */
enum { KIND_FOLD = 1, KIND_PROGS, KIND_FMT, KIND_BUFMODE, KIND_NAMES, KIND_TIMING, KIND_PRIO, KIND_ACCESS, KIND_APP };
enum { PS_BUS, PS_CHANNELS, PS_ACCESS, PS_FORMAT, PS_TIMING, PS_PROGRAMS, PS_LEVELS, PS_TRANSPORT, PS_DETAILS, PS_FILE, PS_COUNT };
static const char* const kSecKey[PS_COUNT] = { "bus", "channels", "access", "format", "timing", "programs", "levels", "transport", "details", "file" };
static const wchar_t* const kSecTitle[PS_COUNT] = { L"BUS", L"CHANNELS", L"ACCESS", L"FORMAT", L"TIMING AND LATENCY", L"OPEN NOW",
                                                L"LEVELS", L"TRANSPORT", L"DETAILS", L"FILE" };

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
    int        sub_sel, sub_res, sub_meter;
} Props;

static Props* props_of(GrPanel* p) { return (Props*)p->ctx; }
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
        v->adding = false;
        v->seq = s.seq;
        v->sel = s;
        v->scroll.pos = 0.0f;
        v->dragging = 0;
        memset(v->m_in, 0, sizeof v->m_in);
        memset(v->m_out, 0, sizeof v->m_out);
        v->nprogs = 0;
        v->have_file = s.kind == GR_SEL_FILE && GetFileAttributesExW(s.path, GetFileExInfoStandard, &v->fa);
    }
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
    if (gr_id_kind(id) == KIND_FOLD) { fold(v, (int)gr_id_index(id)); return; }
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
    watch(v, false);
    gr_panel_free(p);
    free(v);
}
