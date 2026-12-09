#include "ui/gr_buswire.h"
#include "ui/gr_controls.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define FALL 0.82f                  /* each update, a level lets go of this much of what it held */

static int bins_for(uint32_t ch, int* per) {
    if (!ch) { *per = 1; return 0; }
    const int bins = (int)GR_MIN(ch, (uint32_t)GR_BUSWIRE_BINS);
    *per = (int)((ch + (uint32_t)bins - 1u) / (uint32_t)bins);
    return (int)((ch + (uint32_t)*per - 1u) / (uint32_t)*per);
}

void gr_buswire_update(GrBusWire* w, uint32_t bus) {
    if (w->bus != bus || !w->have) { memset(w, 0, sizeof *w); w->bus = bus; }
    w->have = gr_bus_get(bus, &w->info);
    if (!w->have) return;
    w->bins_out = bins_for(w->info.cfg.out_ch, &w->per_out);
    w->bins_in = bins_for(w->info.cfg.in_ch, &w->per_in);
    /* Programs: a slot keeps its levels while the same program is in it */
    GrBusClientInfo now[GR_BUS_CLIENTS];
    const int n = GR_MIN(gr_bus_clients(bus, now, GR_BUS_CLIENTS), GR_BUS_CLIENTS);
    static float lv[GR_BUS_CH_MAX];
    for (int i = 0; i < n; ++i) {
        float held[GR_BUSWIRE_BINS];
        int k = 0;
        while (k < w->nprogs && w->progs[k].slot != now[i].slot) ++k;
        if (k < w->nprogs && w->progs[k].pid == now[i].pid) memcpy(held, w->prog[k], sizeof held);
        else memset(held, 0, sizeof held);
        const int got = gr_bus_client_levels(bus, now[i].slot, lv, GR_BUS_CH_MAX);
        for (int b = 0; b < w->bins_out; ++b) {
            float m = 0.0f;
            for (int c = b * w->per_out; c < GR_MIN((b + 1) * w->per_out, got); ++c) m = fmaxf(m, lv[c]);
            held[b] = fmaxf(m, held[b] * FALL);
        }
        memcpy(w->prog[i], held, sizeof held);
    }
    memcpy(w->progs, now, (size_t)n * sizeof now[0]);
    w->nprogs = n;
    static float in[GR_BUS_CH_MAX];
    const int nin = gr_bus_client_levels(bus, GR_BUS_SEND_LEVELS, in, GR_BUS_CH_MAX);
    /* An output is as loud as the loudest program in it: from the levels only this view reads (the bus'
       own meters are read and cleared by the I/O Browser too, and two readers would split the peaks) */
    for (int b = 0; b < w->bins_out; ++b) {
        float m = 0.0f;
        for (int i = 0; i < n; ++i) m = fmaxf(m, w->prog[i][b]);
        w->out[b] = m;
    }
    for (int b = 0; b < w->bins_in; ++b) {
        float m = 0.0f;
        for (int c = b * w->per_in; c < GR_MIN((b + 1) * w->per_in, nin); ++c) m = fmaxf(m, in[c]);
        w->in[b] = fmaxf(m, w->in[b] * FALL);
    }
}

/* ---- Drawing ------------------------------------------------------------------------------------- */

static float level(float peak) { return peak <= 0.001f ? 0.0f : GR_CLAMP(1.0f + 20.0f * log10f(peak) / 60.0f, 0.0f, 1.0f); }

static GrColor with_alpha(GrColor c, float a) { return (c & 0xFFFFFFu) | ((uint32_t)(GR_CLAMP(a, 0.0f, 1.0f) * 255.0f + 0.5f) << 24); }

/* A wire: an S-curve from a to b, as opaque and thick as the sound in it */
static void wire(GrCanvas* c, const GrUi* ui, float ax, float ay, float bx, float by, float lv, bool idle_line) {
    const float a = lv > 0.0f ? 0.18f + 0.82f * lv : (idle_line ? 0.07f : 0.0f);
    if (a <= 0.0f) return;
    const GrColor col = with_alpha(lv > 0.0f ? GR_C_ACCENT_HI : GR_C_TEXT_FAINT, a);
    const float width = gr_px(ui, 1.0f) * (1.0f + 1.5f * lv);
    const float mx = (ax + bx) * 0.5f;
    float px = ax, py = ay;
    enum { STEPS = 10 };
    for (int i = 1; i <= STEPS; ++i) {
        const float t = (float)i / STEPS, u = 1.0f - t;
        /* cubic Bezier with both handles level, halfway across */
        const float x = u * u * u * ax + 3.0f * u * u * t * mx + 3.0f * u * t * t * mx + t * t * t * bx;
        const float y = u * u * u * ay + 3.0f * u * u * t * ay + 3.0f * u * t * t * by + t * t * t * by;
        gr_canvas_line(c, px, py, x, y, width, col);
        px = x;
        py = y;
    }
}

static void box(GrCanvas* c, GrUi* ui, GrFont* f, GrRectF r, const wchar_t* text, float lv) {
    gr_canvas_frame(c, r, GR_C_PANEL, gr_px(ui, 5.0f), fmaxf(1.0f, gr_px(ui, 1.0f)),
                    lv > 0.0f ? with_alpha(GR_C_ACCENT, 0.35f + 0.65f * lv) : GR_C_LINE);
    if (f && r.h >= gr_px(ui, 14.0f))
        gr_text(c, f, r.x + gr_px(ui, 8.0f), roundf(r.y + r.h * 0.5f + gr_font_cap(f) * 0.5f), text, GR_C_TEXT_DIM, r.w - gr_px(ui, 12.0f));
}

/* Rows of n items of at most max_h, spread over a, centered; returns the height of one */
static float rows_of(int n, float avail, float max_h, float max_gap, float* gap, float* top, float y0) {
    if (n <= 0) { *gap = 0.0f; *top = y0; return 0.0f; }
    const float h = fminf(max_h, (avail - (float)(n - 1) * max_gap) / (float)n);
    *gap = n > 1 ? fminf(max_gap, (avail - h * (float)n) / (float)(n - 1)) : 0.0f;
    *top = y0 + (avail - (h * (float)n + *gap * (float)(n - 1))) * 0.5f;
    return h;
}

/* One map. The bus is Greedy's: its channels are where the wires end, at the edge facing the other map.
   to_greedy: programs at the left play into the outputs at the right. Otherwise mirrored: the inputs at
   the left (what Greedy sends) go to the programs at the right. */
static void band(const GrBusWire* w, GrUi* ui, GrRectF r, bool to_greedy) {
    GrCanvas* c = ui->canvas;
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.5f * ui->scale);
    GrFont* hf = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_SECTION_PX * ui->scale);
    if (!f || !hf) return;
    const float pad = gr_px(ui, 12.0f), head = gr_px(ui, 24.0f);
    gr_text(c, hf, r.x + pad, roundf(r.y + gr_px(ui, 16.0f)), to_greedy ? L"PROGRAMS PLAY INTO THE BUS" : L"GREEDY SENDS TO THE PROGRAMS", GR_C_TEXT_FAINT, r.w - 2.0f * pad);
    const GrRectF a = { r.x + pad, r.y + head, r.w - 2.0f * pad, r.h - head - gr_px(ui, 6.0f) };
    if (a.h < gr_px(ui, 20.0f) || a.w < gr_px(ui, 160.0f)) return;
    /* As many channel rows as fit at a readable height: the measured groups are merged further when
       there is little room (a merged row is as loud as its loudest part) */
    const int fine = to_greedy ? w->bins_out : w->bins_in;
    const float min_row = gr_px(ui, 16.0f), row_gap = gr_px(ui, 2.0f);
    const int fit = GR_MAX(1, (int)((a.h + row_gap) / (min_row + row_gap)));
    const int merge = fine > fit ? (fine + fit - 1) / fit : 1;
    const int bins = (fine + merge - 1) / merge;
    const int per = (to_greedy ? w->per_out : w->per_in) * merge;
    const int np = w->nprogs;
    float lv_bins[GR_BUSWIRE_BINS], prog[GR_BUS_CLIENTS][GR_BUSWIRE_BINS];
    for (int b = 0; b < bins; ++b) {
        float m = 0.0f;
        for (int k = b * merge; k < GR_MIN((b + 1) * merge, fine); ++k) m = fmaxf(m, (to_greedy ? w->out : w->in)[k]);
        lv_bins[b] = m;
        for (int i = 0; i < np; ++i) {
            float pm = 0.0f;
            if (to_greedy) for (int k = b * merge; k < GR_MIN((b + 1) * merge, fine); ++k) pm = fmaxf(pm, w->prog[i][k]);
            else pm = m;                                   /* every program gets the same send */
            prog[i][b] = pm;
        }
    }
    /* Columns: programs and channels at either side, the wires between */
    const float pw = fminf(gr_px(ui, 190.0f), a.w * 0.38f), cw = fminf(gr_px(ui, 78.0f), a.w * 0.2f);
    const float px = to_greedy ? a.x : a.x + a.w - pw;
    const float chx = to_greedy ? a.x + a.w - cw : a.x;
    const float wire_p = to_greedy ? px + pw : px;          /* where wires leave the programs */
    const float wire_c = to_greedy ? chx : chx + cw;        /* and reach the channels */
    float pgap, ptop, bgap, btop;
    const float ph = rows_of(np, a.h, gr_px(ui, 30.0f), gr_px(ui, 4.0f), &pgap, &ptop, a.y);
    const float bh = rows_of(bins, a.h, gr_px(ui, 20.0f), row_gap, &bgap, &btop, a.y);
    const bool idle = np * bins <= 384;                    /* the idle wires too, while there are few */
    for (int b = 0; b < bins; ++b) {
        const float by = btop + (float)b * (bh + bgap) + bh * 0.5f;
        for (int i = 0; i < np; ++i) {
            const float py = ptop + (float)i * (ph + pgap) + ph * 0.5f;
            if (to_greedy) wire(c, ui, wire_p, py, wire_c, by, level(prog[i][b]), idle);
            else wire(c, ui, wire_c, by, wire_p, py, level(prog[i][b]), idle);
        }
    }
    for (int i = 0; i < np; ++i) {
        float loud = 0.0f;
        for (int b = 0; b < bins; ++b) loud = fmaxf(loud, prog[i][b]);
        box(c, ui, f, (GrRectF){ px, ptop + (float)i * (ph + pgap), pw, ph }, w->progs[i].exe, level(loud));
    }
    if (!np) {
        const wchar_t* t = L"No program has it open";
        const float tw = fminf(gr_font_width(f, t, -1), pw);
        gr_text(c, f, to_greedy ? px : px + pw - tw, roundf(a.y + a.h * 0.5f), t, GR_C_TEXT_FAINT, pw);
    }
    /* The channels, as small meters filling toward the programs */
    for (int b = 0; b < bins; ++b) {
        const GrRectF br = { chx, btop + (float)b * (bh + bgap), cw, bh };
        const float l = level(lv_bins[b]);
        gr_canvas_rect(c, br, GR_C_PANEL, gr_px(ui, 3.0f));
        if (l > 0.0f) {
            const float fw = roundf(br.w * l);
            gr_canvas_rect(c, (GrRectF){ to_greedy ? br.x + br.w - fw : br.x, br.y, fw, br.h }, with_alpha(GR_C_ACCENT, 0.25f + 0.5f * l), gr_px(ui, 3.0f));
        }
        if (bh >= gr_px(ui, 13.0f)) {
            wchar_t t[24];
            const int c0 = b * per + 1, c1 = GR_MIN((b + 1) * per, (int)(to_greedy ? w->info.cfg.out_ch : w->info.cfg.in_ch));
            if (c0 == c1) swprintf(t, 24, L"%ls %d", to_greedy ? L"Out" : L"In", c0);
            else swprintf(t, 24, L"%d\x2013%d", c0, c1);
            gr_text(c, f, br.x + gr_px(ui, 6.0f), roundf(br.y + br.h * 0.5f + gr_font_cap(f) * 0.5f), t, GR_C_TEXT_DIM, br.w - gr_px(ui, 8.0f));
        }
    }
}

void gr_buswire_draw(const GrBusWire* w, GrUi* ui, GrRectF r) {
    if (!w->have) return;
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    if (r.w >= gr_px(ui, 760.0f)) {
        /* Side by side, each the whole height: outputs and inputs face each other in the middle */
        const float mid = roundf(r.x + r.w * 0.5f);
        band(w, ui, (GrRectF){ r.x, r.y, mid - r.x, r.h }, true);
        gr_canvas_rect(ui->canvas, (GrRectF){ mid, r.y, line, r.h }, GR_C_LINE, 0.0f);
        band(w, ui, (GrRectF){ mid + line, r.y, r.x + r.w - mid - line, r.h }, false);
        return;
    }
    const float split = roundf(r.y + r.h * (w->bins_out + 1) / (float)(w->bins_out + w->bins_in + 2));
    band(w, ui, (GrRectF){ r.x, r.y, r.w, split - r.y }, true);
    gr_canvas_rect(ui->canvas, (GrRectF){ r.x, split, r.w, line }, GR_C_LINE, 0.0f);
    band(w, ui, (GrRectF){ r.x, split + line, r.w, r.y + r.h - split - line }, false);
}