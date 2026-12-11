#include "ui/gr_preview_panel.h"
#include "base/gr_clock.h"
#include "base/gr_events.h"
#include "media/gr_preview.h"
#include "scene/gr_studio.h"
#include "scene/gr_pictures.h"
#include "media/gr_previewof.h"
#include "ui/gr_dnd.h"
#include "ui/gr_scenedraw.h"
#include "ui/gr_buswire.h"
#include "ui/gr_controls.h"
#include "ui/gr_gradeui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct View {
    GrPanel         panel;
    GrPreviewSource src;
    GrRectF         stage, bar;
    int             sub, sub_meter;
    bool            watching, bus_watch;
    GrBusWire       wire;                   /* experimental */
    /* An audio source's waveform: how much it shows, how tall, and whether it follows the present */
    double          span;                   /* seconds across */
    float           gain;                   /* amplitude zoom, x1 and up */
    bool            paused;
    double          right;                  /* paused: the sample at the right edge */
    double          paused_at;              /* the present when it was paused: the ruler counts from it */
    bool            panning;
    float           pan_x;
    double          pan_right;
    GrRectF         wave;                   /* where the lanes are */
    /* A picture: fitted (zoom 0) or this many screen pixels per picture pixel, around this point of it */
    float           zoom, fit;
    double          cx, cy;                 /* 0..1 across the picture */
    int             pw, ph;                 /* the picture's size, as last drawn */
    bool            pic_pan;
    float           pan_px, pan_py;
    double          pan_cx, pan_cy;
    GrRectF         pic;                    /* where the picture goes (the stage, less the transport) */
    GrRectF         track;                  /* a video file's timeline */
    bool            scrubbing, was_playing;
    bool            whole;                  /* an audio file: all of it in view */
    float           mx, my;                 /* the mouse, while over the body */
    bool            over;
    int             sub_studio, sub_pictures;
    GrDrawList      scratch;                /* a scene's draw list, kept between frames */
    GrGradeUi*      grade;                  /* the colour tools: tabs in the bar, tools over the picture */
    GrRectF         shown;                  /* where the picture went, fitted */
    bool            dropping;               /* something that can be shown here is being dragged over it */
    GrRectF         tabs_at;                /* where the colour tools' tabs went in the bar */
} View;

enum { HIT_LIVE = 1, HIT_WAVE, HIT_PIC, HIT_FIT, HIT_ONE, HIT_PLAY, HIT_BACK, HIT_FWD, HIT_TRACK };
#define ZOOM_MAX 64.0f
#define SPAN_DEFAULT 4.0
#define SPAN_MIN     0.002                 /* 2 ms: single samples, joined */

static View* view_of(GrPanel* p) { return (View*)p->ctx; }

/* What it keeps going while it can be seen: pictures, and the bus' levels when it shows a bus */
static void follow(View* v) {
    const bool on = v->panel.shown;
    if (on != v->watching) { v->watching = on; gr_preview_watch(on); }
    if (!on || v->src.kind != GR_PREVIEW_SCENE) gr_pictures_hide(GR_VIEW_PREVIEW);
    const bool bus = on && v->src.kind == GR_PREVIEW_BUS;
    if (bus != v->bus_watch) { v->bus_watch = bus; gr_buses_watch(bus); }
}

static void on_preview(void* ctx, const GrEvent* e) {
    View* v = (View*)ctx;
    if (e->a == GR_PREVIEW_SOURCE) {
        gr_preview_get(&v->src);
        v->paused = v->panning = false;
        if (v->src.kind == GR_PREVIEW_SOUND) { v->paused = v->whole = true; v->gain = 1.0f; }   /* a file is looked at, not followed */
        v->zoom = 0.0f;                                    /* a new source starts fitted */
        v->cx = v->cy = 0.5;
        if (v->src.kind == GR_PREVIEW_BUS) gr_buswire_update(&v->wire, (uint32_t)v->src.ext);
        follow(v);
        gr_panel_damage_all(&v->panel);
    } else {
        gr_preview_heard();
        gr_panel_damage(&v->panel, v->stage);
        gr_panel_damage(&v->panel, v->bar);                 /* its numbers */
    }
}

static void on_meter(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (!v->bus_watch) return;
    gr_buswire_update(&v->wire, (uint32_t)v->src.ext);
    gr_panel_damage(&v->panel, v->stage);
    gr_panel_damage(&v->panel, v->bar);
}

/* ---- An audio source as a waveform --------------------------------------------------------------- */

static float db_of(float v) { return v > 1e-9f ? 20.0f * log10f(v) : -200.0f; }

/* The ruler's step: the first of 1, 2, 5 x 10^n wide enough for its labels */
static double ruler_step(double secs_per_px, float min_px) {
    const double want = secs_per_px * min_px;
    double step = 1e-4;
    for (int i = 0; i < 60; ++i) {
        const double m = (i % 3 == 0) ? 1.0 : (i % 3 == 1) ? 2.0 : 5.0;
        const double s = m * pow(10.0, floor(i / 3) - 4);
        if (s >= want) { step = s; break; }
        step = s;
    }
    return step;
}

static void time_label(double secs, double step, wchar_t* out, int cap) {
    const double a = fabs(secs);
    if (a < 1e-9) { swprintf(out, cap, L"now"); return; }
    if (step < 0.01) swprintf(out, cap, L"%.1f ms", -a * 1000.0);
    else if (step < 1.0) swprintf(out, cap, L"%.2f s", -a);
    else if (a < 60.0) swprintf(out, cap, L"%.0f s", -a);
    else swprintf(out, cap, L"-%d:%02d", (int)(a / 60.0), (int)fmod(a, 60.0));
}

/* A time from a file's start, as precise as the ruler's step: 1:23, 1:23.4, 0:00.0125 */
static void file_time(double secs, double step, wchar_t* out, int cap) {
    const int d = step >= 1.0 ? 0 : step >= 0.1 ? 1 : step >= 0.01 ? 2 : step >= 0.001 ? 3 : 4;
    const int m = (int)(secs / 60.0);
    double r = secs - m * 60.0;
    if (r < 0.0) r = 0.0;
    swprintf(out, cap, L"%d:%0*.*f", m, d ? d + 3 : 2, d, r);
}

/* An audio file's length in frames: as the file says while it decodes (at least what is decoded).
   Only under gr_preview_scope_lock, as everything given a scope here. */
static double sound_len(const GrScope* sc) {
    GrPreviewStats st;
    gr_preview_stats_locked(&st);
    return fmax((double)st.length, (double)gr_scope_written(sc));
}

static void draw_wave(View* v, GrUi* ui, GrRectF s, const GrScope* sc) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, 10.5f * ui->scale);
    GrFont* num = gr_font_get(ui->fonts, GR_FONT_UI, 600, 11.0f * ui->scale);
    if (!small || !num) return;
    const int n = gr_scope_channels(sc);
    const double rate = gr_scope_rate(sc);
    const double written = (double)gr_scope_written(sc);
    const double oldest = (double)gr_scope_oldest(sc);
    const bool file = v->src.kind == GR_PREVIEW_SOUND;
    const double length = file ? sound_len(sc) : 0.0;             /* a file's frames */
    const double keep = file ? fmax(length / rate, SPAN_MIN) : gr_scope_seconds(sc);
    if (v->span <= 0.0) v->span = SPAN_DEFAULT;
    if (v->gain < 1.0f) v->gain = 1.0f;
    if (file && v->whole) { v->span = keep; v->right = keep * rate; }
    if (v->span > keep) v->span = keep;

    /* Tools along the top: back to the present (all of a file), and what the view is set to */
    const float pad = gr_px(ui, GR_PAD), bar_h = gr_px(ui, 34.0f), bh = gr_px(ui, 24.0f);
    const float by = s.y + roundf((bar_h - bh) * 0.5f);
    const wchar_t* lb = file ? L"Whole file" : v->paused ? L"Back to live" : L"Live";
    const bool can = file ? !v->whole : v->paused;
    const float bw = gr_button_width(ui, lb, GR_ICON_COUNT);
    gr_button(ui, p, HIT_LIVE, (GrRectF){ s.x + pad, by, bw, bh }, lb, GR_ICON_COUNT, can, can);
    gr_hit_tip(p, file ? L"Whole file\nAll of it in view (or double-click the waveform)" : L"Live\nBack to following the present after looking back (dragging the waveform, or Space)");
    wchar_t t[160];
    const double sp = v->span;
    if (file) {
        GrPreviewStats st;
        gr_preview_stats_locked(&st);
        wchar_t len[32];
        file_time(length / rate, 0.001, len, 32);
        swprintf(t, 160, L"%.*f %ls across  \x00B7  amplitude \x00D7%.*f (%+.0f dB)  \x00B7  %ls long",
                 sp < 0.1 ? 1 : 2, sp < 1.0 ? sp * 1000.0 : sp, sp < 1.0 ? L"ms" : L"s",
                 v->gain < 10.0f ? 1 : 0, v->gain, db_of(v->gain), len);
        if (st.loading && length > 0.0) {
            const size_t k = wcslen(t);
            swprintf(t + k, 160 - k, L"  \x00B7  decoding %.0f%%", 100.0 * written / length);
        }
    } else {
        swprintf(t, 160, L"%.*f %ls across  \x00B7  amplitude \x00D7%.*f (%+.0f dB)  \x00B7  %.0f s of history",
                 sp < 0.1 ? 1 : 2, sp < 1.0 ? sp * 1000.0 : sp, sp < 1.0 ? L"ms" : L"s",
                 v->gain < 10.0f ? 1 : 0, v->gain, db_of(v->gain), keep);
    }
    const float base = roundf(s.y + bar_h * 0.5f + gr_font_cap(small) * 0.5f);
    const wchar_t* hint = file ? L"Wheel: time  \x00B7  Shift+wheel: amplitude  \x00B7  Drag: move  \x00B7  Double-click: whole file"
                               : L"Wheel: time  \x00B7  Shift+wheel: amplitude  \x00B7  Drag: look back  \x00B7  Space: pause";
    /* The readout and, at the right, the hint while both fit: never over each other */
    const float hw = gr_font_width(small, hint, -1), tx = s.x + pad + bw + gr_px(ui, 12.0f), tw = gr_font_width(small, t, -1);
    const bool show_hint = tx + tw + gr_px(ui, 24.0f) + hw <= s.x + s.w - pad;
    gr_text(c, small, tx, base, t, GR_C_TEXT_DIM, fmaxf(0.0f, s.x + s.w - pad - tx));
    if (show_hint) gr_text(c, small, s.x + s.w - pad - hw, base, hint, GR_C_TEXT_FAINT, 0.0f);

    /* Lanes: the channel's number, its waveform, its levels of the last moment */
    const float ruler_h = gr_px(ui, 24.0f), label_w = gr_px(ui, 30.0f), read_w = gr_px(ui, 92.0f), gap = gr_px(ui, 4.0f);
    const GrRectF area = { s.x + label_w, s.y + bar_h, fmaxf(0.0f, s.w - label_w - read_w), fmaxf(0.0f, s.h - bar_h - ruler_h) };
    v->wave = area;
    gr_hit_add(p, HIT_WAVE, area, GR_CURSOR_SIZEWE);
    const float lane = (area.h - gap * (float)(n - 1)) / (float)n;
    if (lane < 4.0f || area.w < 16.0f) return;
    const double right = v->paused ? v->right : written;
    const double left = right - v->span * rate;
    const double spx = v->span * rate / area.w;                  /* samples per pixel */
    const float one = fmaxf(1.0f, gr_px(ui, 1.0f));
    for (int ch = 0; ch < n; ++ch) {
        const float y0 = roundf(area.y + (float)ch * (lane + gap));
        const float lh = roundf(lane);
        const float mid = y0 + lh * 0.5f, half = lh * 0.5f - one;
        gr_canvas_rect(c, (GrRectF){ area.x, y0, area.w, lh }, GR_RGB(0x101015), 0.0f);
        /* Guides: the middle, -6 dB and full scale when the zoom shows them */
        gr_canvas_rect(c, (GrRectF){ area.x, roundf(mid), area.w, one }, GR_C_LINE, 0.0f);
        const float g6 = 0.5011872f * v->gain;
        if (g6 < 1.0f) {
            gr_canvas_rect(c, (GrRectF){ area.x, roundf(mid - half * g6), area.w, one }, GR_RGBA(0xFFFFFF, 0x0C), 0.0f);
            gr_canvas_rect(c, (GrRectF){ area.x, roundf(mid + half * g6), area.w, one }, GR_RGBA(0xFFFFFF, 0x0C), 0.0f);
        }
        if (lh >= gr_px(ui, 12.0f)) {
            swprintf(t, 8, L"%d", ch + 1);
            gr_text(c, small, s.x + pad * 0.5f, roundf(mid + gr_font_cap(small) * 0.5f), t, GR_C_TEXT_FAINT, label_w);
        }
        /* The waveform, a column per pixel: from lowest to highest, the power lighter inside */
        float x = area.x;
        for (int col = 0; col < (int)area.w; ++col, x += 1.0f) {
            const double a = left + (double)col * spx, b = a + spx;
            if (b < oldest) continue;
            GrScopeSpan sp1;
            if (!gr_scope_span(sc, ch, a, b, &sp1)) continue;
            const float hi = fminf(1.0f, sp1.hi * v->gain), lo = fmaxf(-1.0f, sp1.lo * v->gain);
            float top = roundf(mid - half * hi), bot = roundf(mid - half * lo);
            if (bot - top < one) bot = top + one;
            const bool clip = sp1.hi >= 0.999f || sp1.lo <= -0.999f;
            gr_canvas_rect(c, (GrRectF){ x, top, 1.0f, bot - top }, clip ? GR_C_CLOSE : GR_C_ACCENT, 0.0f);
            if (spx > 4.0) {
                const float r = fminf(1.0f, sp1.rms * v->gain);
                const float rt = fmaxf(roundf(mid - half * r), top), rb = fminf(roundf(mid + half * r), bot);   /* never past the signal */
                if (rb - rt >= one) gr_canvas_rect(c, (GrRectF){ x, rt, 1.0f, rb - rt }, GR_C_ACCENT_HI, 0.0f);
            }
        }
        /* Peak and RMS in dBFS: of the last 300 ms when live, of what is in view for a file */
        GrScopeSpan last;
        if (lh >= gr_px(ui, 14.0f) && gr_scope_span(sc, ch, file ? fmax(left, 0.0) : right - rate * 0.3, file ? fmin(right, written) : right, &last)) {
            const float pk = fmaxf(fabsf(last.hi), fabsf(last.lo));
            const float rx = area.x + area.w + gr_px(ui, 10.0f);
            if (pk > 1e-5f) swprintf(t, 16, L"%.1f", db_of(pk)); else swprintf(t, 16, L"-inf");
            gr_text(c, num, rx, roundf(mid + gr_font_cap(num) * 0.5f), t, pk >= 0.999f ? GR_C_CLOSE : GR_C_TEXT, gr_px(ui, 40.0f));
            if (last.rms > 1e-5f) swprintf(t, 16, L"%.1f", db_of(last.rms)); else swprintf(t, 16, L"-inf");
            gr_text(c, small, rx + gr_px(ui, 42.0f), roundf(mid + gr_font_cap(small) * 0.5f), t, GR_C_TEXT_FAINT, gr_px(ui, 40.0f));
        }
    }
    /* Headings of the readouts, and the ruler */
    const float hy = roundf(area.y + area.h + gr_px(ui, 18.0f));
    gr_text(c, small, area.x + area.w + gr_px(ui, 10.0f), hy, L"peak", GR_C_TEXT_FAINT, 0.0f);
    gr_text(c, small, area.x + area.w + gr_px(ui, 52.0f), hy, L"rms", GR_C_TEXT_FAINT, 0.0f);
    const double spp = v->span / area.w;
    const double step = ruler_step(spp, gr_px(ui, 70.0f));
    const double now_s = (v->paused ? v->paused_at : written) / rate, right_s = right / rate;
    const float ry = area.y + area.h + gr_px(ui, 2.0f);
    if (file) {
        /* A file's ruler: from its start */
        const double left_s = right_s - v->span;
        double tk = ceil(left_s / step) * step;
        for (int i = 0; i < 400 && tk <= right_s; ++i, tk += step) {
            const float xx = roundf(area.x + (float)((tk - left_s) / spp));
            gr_canvas_rect(c, (GrRectF){ xx, ry, one, gr_px(ui, 4.0f) }, GR_C_LINE, 0.0f);
            file_time(tk, step, t, 24);
            const float tw = gr_font_width(small, t, -1);
            gr_text(c, small, fminf(fmaxf(xx - tw * 0.5f, area.x), area.x + area.w - tw), roundf(ry + gr_px(ui, 16.0f)), t, GR_C_TEXT_FAINT, 0.0f);
        }
        return;
    }
    /* Ticks on whole multiples of the step, counted back from the present */
    double tk = floor((right_s - now_s) / step) * step;
    for (int i = 0; i < 400; ++i, tk -= step) {
        const double xs = (now_s + tk - (right_s - v->span)) / spp;
        if (xs < 0.0) break;
        if (xs > area.w) continue;
        const float xx = roundf(area.x + (float)xs);
        gr_canvas_rect(c, (GrRectF){ xx, ry, one, gr_px(ui, 4.0f) }, GR_C_LINE, 0.0f);
        time_label(tk, step, t, 24);
        const float tw = gr_font_width(small, t, -1);
        gr_text(c, small, fminf(xx - tw * 0.5f, area.x + area.w - tw), roundf(ry + gr_px(ui, 16.0f)), t, GR_C_TEXT_FAINT, 0.0f);
    }
}

/* ---- A picture: fitted, or looked at closely ----------------------------------------------------- */

static void clamp_picture(View* v, GrRectF s) {
    if (v->zoom <= 0.0f || v->pw <= 0) return;
    /* Down to fitted, or to one to one for a picture smaller than the view */
    const float lower = fminf(v->fit, 1.0f);
    if (v->zoom < lower) v->zoom = lower;
    if (fabsf(v->zoom - v->fit) <= v->fit * 1e-4f || (v->zoom < v->fit && v->fit <= 1.0f)) { v->zoom = 0.0f; v->cx = v->cy = 0.5; return; }
    if (v->zoom > ZOOM_MAX) v->zoom = ZOOM_MAX;
    /* The picture never leaves the middle: at most half the view of empty space on a side */
    const double hw = s.w * 0.5 / (v->zoom * v->pw), hh = s.h * 0.5 / (v->zoom * v->ph);
    v->cx = hw >= 0.5 ? 0.5 : fmin(fmax(v->cx, hw), 1.0 - hw);
    v->cy = hh >= 0.5 ? 0.5 : fmin(fmax(v->cy, hh), 1.0 - hh);
}

static void draw_picture(View* v, GrUi* ui, GrRectF s, ID3D11ShaderResourceView* srv, int pw, int ph, bool tools) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    v->pic = s;
    if (pw != v->pw || ph != v->ph) { v->pw = pw; v->ph = ph; }
    v->fit = fminf(s.w / (float)pw, s.h / (float)ph);
    clamp_picture(v, s);
    const float k = v->zoom > 0.0f ? v->zoom : v->fit;
    gr_hit_add(p, HIT_PIC, s, v->zoom > 0.0f ? GR_CURSOR_HAND : GR_CURSOR_ARROW);
    double ox, oy, kx = k, ky = k;                      /* where picture pixel (0,0) lands, and how big pixels are */
    if (v->zoom <= 0.0f) {
        /* Fitted whole, centered, on whole pixels */
        const float w = roundf((float)pw * k), h = roundf((float)ph * k);
        ox = roundf(s.x + (s.w - w) * 0.5f);
        oy = roundf(s.y + (s.h - h) * 0.5f);
        kx = w / (double)pw;
        ky = h / (double)ph;
        gr_canvas_image(c, (GrRectF){ (float)ox, (float)oy, w, h }, srv, (GrRectF){ 0.0f, 0.0f, 1.0f, 1.0f }, 1.0f);
        v->shown = (GrRectF){ (float)ox, (float)oy, w, h };
    } else {
        /* Only the part in view, so a huge zoom keeps its precision; sharp pixels from 2x */
        const double x0 = s.x + s.w * 0.5 - v->cx * pw * k, y0 = s.y + s.h * 0.5 - v->cy * ph * k;
        ox = x0;
        oy = y0;
        const double ax = fmax(x0, s.x), ay = fmax(y0, s.y);
        const double bx = fmin(x0 + pw * k, s.x + s.w), by = fmin(y0 + ph * k, s.y + s.h);
        if (bx > ax && by > ay) {
            const GrRectF uv = { (float)((ax - x0) / (pw * k)), (float)((ay - y0) / (ph * k)), (float)((bx - ax) / (pw * k)), (float)((by - ay) / (ph * k)) };
            const GrRectF dst = { (float)ax, (float)ay, (float)(bx - ax), (float)(by - ay) };
            if (k >= 2.0f) gr_canvas_image_sharp(c, dst, srv, uv, 1.0f);
            else gr_canvas_image(c, dst, srv, uv, 1.0f);
            /* Close enough to count them: the pixel grid */
            if (k >= 12.0f) {
                const GrColor g = GR_RGBA(0x000000, 0x50);
                const int i0 = (int)ceil((ax - x0) / k), i1 = (int)floor((bx - x0) / k);
                for (int i = i0; i <= i1 && i - i0 < 400; ++i) gr_canvas_rect(c, (GrRectF){ (float)floor(x0 + i * k), (float)ay, 1.0f, (float)(by - ay) }, g, 0.0f);
                const int j0 = (int)ceil((ay - y0) / k), j1 = (int)floor((by - y0) / k);
                for (int j = j0; j <= j1 && j - j0 < 400; ++j) gr_canvas_rect(c, (GrRectF){ (float)ax, (float)floor(y0 + j * k), (float)(bx - ax), 1.0f }, g, 0.0f);
            }
        }
    }
    if (!tools) return;                                 /* the colour tools are over it: theirs is the room */
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.0f * ui->scale);
    /* Under the pointer: which pixel, and its colour (read back from the card a frame late) */
    if (v->over && small && gr_rectf_has(s, v->mx, v->my)) {
        const int ix = (int)floor((v->mx - ox) / kx), iy = (int)floor((v->my - oy) / ky);
        if (ix >= 0 && iy >= 0 && ix < pw && iy < ph) {
            if (kx >= 12.0) {
                const float px0 = (float)floor(ox + ix * kx), py0 = (float)floor(oy + iy * ky);
                gr_canvas_frame(c, (GrRectF){ px0, py0, (float)ceil(kx), (float)ceil(ky) }, 0, 0.0f, fmaxf(1.0f, gr_px(ui, 1.0f)), GR_RGBA(0xFFFFFF, 0xC0));
            }
            uint32_t px = 0;
            const bool have = gr_preview_pixel(ui->dev, ix, iy, &px);
            wchar_t t[96];
            int r = (int)((px >> 16) & 0xFF), g = (int)((px >> 8) & 0xFF), b = (int)(px & 0xFF);
            const int a = (int)(px >> 24);
            if (a > 0 && a < 255) { r = r * 255 / a; g = g * 255 / a; b = b * 255 / a; }   /* stored premultiplied */
            if (!have) swprintf(t, 96, L"X %d   Y %d", ix, iy);
            else if (a < 255) swprintf(t, 96, L"X %d   Y %d     R %d   G %d   B %d   A %d     #%02X%02X%02X", ix, iy, r, g, b, a, r, g, b);
            else swprintf(t, 96, L"X %d   Y %d     R %d   G %d   B %d     #%02X%02X%02X", ix, iy, r, g, b, r, g, b);
            const float bh = gr_px(ui, 24.0f), m = gr_px(ui, 10.0f), sw = have ? gr_px(ui, 12.0f) : 0.0f;
            const float tw = gr_font_width(small, t, -1);
            const GrRectF pill = { s.x + m, s.y + s.h - m - bh, tw + sw + gr_px(ui, have ? 26.0f : 16.0f), bh };
            gr_canvas_rect(c, pill, GR_RGBA(0x0B0B0E, 0xC8), gr_px(ui, 4.0f));
            float tx = pill.x + gr_px(ui, 8.0f);
            if (have) {
                gr_canvas_frame(c, (GrRectF){ tx, roundf(pill.y + (bh - sw) * 0.5f), sw, sw }, GR_RGB((uint32_t)((r << 16) | (g << 8) | b)), gr_px(ui, 2.0f), 1.0f, GR_RGBA(0xFFFFFF, 0x40));
                tx += sw + gr_px(ui, 8.0f);
            }
            gr_text(c, small, tx, roundf(pill.y + bh * 0.5f + gr_font_cap(small) * 0.5f), t, GR_C_TEXT_DIM, 0.0f);
        }
    }
    /* Bottom right: how close, fitted or one to one */
    const float bh = gr_px(ui, 24.0f), m = gr_px(ui, 10.0f);
    const float w1 = gr_button_width(ui, L"1:1", GR_ICON_COUNT), wf = gr_button_width(ui, L"Fit", GR_ICON_COUNT);
    const float by2 = s.y + s.h - m - bh;
    float x = s.x + s.w - m - w1;
    gr_button(ui, p, HIT_ONE, (GrRectF){ x, by2, w1, bh }, L"1:1", GR_ICON_COUNT, false, fabsf(k - 1.0f) > 1e-3f);
    gr_hit_tip(p, L"1:1\nOne picture pixel on one screen pixel: to judge focus, noise and compression");
    x -= wf + gr_px(ui, 6.0f);
    gr_button(ui, p, HIT_FIT, (GrRectF){ x, by2, wf, bh }, L"Fit", GR_ICON_COUNT, false, v->zoom > 0.0f);
    gr_hit_tip(p, L"Fit\nThe whole picture in view. The wheel zooms around the pointer; drag to move around");
    if (small) {
        wchar_t t[48];
        swprintf(t, 48, k >= 10.0f ? L"%.0f%%" : L"%.1f%%", k * 100.0f);
        const float tw = gr_font_width(small, t, -1);
        gr_canvas_rect(c, (GrRectF){ x - tw - gr_px(ui, 18.0f), by2, tw + gr_px(ui, 12.0f), bh }, GR_RGBA(0x0B0B0E, 0xC0), gr_px(ui, 4.0f));
        gr_text(c, small, x - tw - gr_px(ui, 12.0f), roundf(by2 + bh * 0.5f + gr_font_cap(small) * 0.5f), t, GR_C_TEXT_DIM, 0.0f);
    }
}

static bool is_picture(int kind) {
    return kind == GR_PREVIEW_SCREEN || kind == GR_PREVIEW_WINDOW || kind == GR_PREVIEW_CAMERA || kind == GR_PREVIEW_VIDEO || kind == GR_PREVIEW_IMAGE;
}

/* A picture as it leaves its source's processing (its grade, applied on the card at the size it is seen). The
   Preview is a monitor: the processing is edited in the Processors window, never over this picture. */
static void show_picture(View* v, GrUi* ui, GrRectF s, ID3D11ShaderResourceView* srv, int pw, int ph, uint64_t frame) {
    if (!v->grade) { draw_picture(v, ui, s, srv, pw, ph, true); return; }
    const float scale = v->zoom > 0.0f ? v->zoom : fminf(s.w / (float)pw, s.h / (float)ph);
    ID3D11ShaderResourceView* shown = gr_gradeui_picture(v->grade, ui, &v->src, srv, pw, ph, frame, scale);
    draw_picture(v, ui, s, shown, pw, ph, true);
}

/* Zoom by k around a point of the view: the picture point under it stays under it */
static void zoom_at(View* v, float x, float y, float k) {
    const GrRectF s = v->pic;
    const float from = v->zoom > 0.0f ? v->zoom : v->fit;
    if (v->zoom <= 0.0f) { v->cx = v->cy = 0.5; }
    const double px = v->cx + (x - (s.x + s.w * 0.5)) / (from * v->pw);
    const double py = v->cy + (y - (s.y + s.h * 0.5)) / (from * v->ph);
    float to = from * k;
    if (to > ZOOM_MAX) to = ZOOM_MAX;
    v->zoom = to;
    v->cx = px - (x - (s.x + s.w * 0.5)) / (to * v->pw);
    v->cy = py - (y - (s.y + s.h * 0.5)) / (to * v->ph);
    clamp_picture(v, s);
}

static void clamp_view(View* v, const GrScope* sc) {
    const bool file = v->src.kind == GR_PREVIEW_SOUND;
    const double rate = gr_scope_rate(sc);
    const double w = file ? sound_len(sc) : (double)gr_scope_written(sc), o = file ? 0.0 : (double)gr_scope_oldest(sc);
    const double keep = file ? fmax(w / rate, SPAN_MIN) : gr_scope_seconds(sc);
    if (v->span < SPAN_MIN) v->span = SPAN_MIN;
    if (v->span > keep) v->span = keep;
    if (v->gain < 1.0f) v->gain = 1.0f;
    if (v->gain > 1000.0f) v->gain = 1000.0f;
    if (v->paused) {
        if (v->right > w) v->right = w;
        if (v->right < o + v->span * rate) v->right = fmin(w, o + v->span * rate);
    }
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    View* v = view_of(p);
    if (is_picture(v->src.kind) && v->pw > 0 && gr_rectf_has(v->pic, x, y)) {
        if (gr_gradeui_fitted(v->grade)) return true;           /* a tool is over it: it stays fitted */
        zoom_at(v, x, y, (float)exp(-(double)dy * 0.006));      /* a notch is 48 px: x1.33 */
        gr_panel_damage(p, v->stage);
        return true;
    }
    if ((v->src.kind != GR_PREVIEW_AUDIO && v->src.kind != GR_PREVIEW_SOUND) || !gr_rectf_has(v->wave, x, y)) return false;
    const GrScope* sc = gr_preview_scope_lock();
    if (sc) {
        if (GetKeyState(VK_SHIFT) >= 0) v->whole = false;
        const double k = exp((double)dy * 0.004);
        if (GetKeyState(VK_SHIFT) < 0) v->gain = (float)(v->gain / k);
        else {
            /* Live: the present stays at the right. Paused: the instant under the pointer stays put. */
            const double rate = gr_scope_rate(sc);
            if (v->paused) {
                const double f = (double)((x - v->wave.x) / v->wave.w);
                const double at = v->right - (1.0 - f) * v->span * rate;
                v->span *= k;
                clamp_view(v, sc);
                v->right = at + (1.0 - f) * v->span * rate;
            } else {
                v->span *= k;
            }
        }
        clamp_view(v, sc);
    }
    gr_preview_scope_unlock();
    gr_panel_damage(p, v->stage);
    return true;
}

static void seek_at(View* v, float x);

static void go_live(View* v) {
    v->panning = false;
    if (v->src.kind == GR_PREVIEW_SOUND) v->whole = true;         /* a file: all of it again */
    else v->paused = false;
    gr_panel_damage(&v->panel, v->stage);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)shift;
    View* v = view_of(p);
    if (gr_gradeui_owns(id)) { gr_gradeui_press(v->grade, p, id, x, y, clicks, ctrl); return; }
    if (id == HIT_LIVE) { go_live(v); return; }
    if (id == HIT_FIT) { v->zoom = 0.0f; gr_panel_damage(p, v->stage); return; }
    if (id == HIT_PLAY) { GrPreviewTransport tr; gr_preview_transport(&tr); gr_preview_play(tr.paused); gr_panel_damage(p, v->stage); return; }
    if (id == HIT_BACK || id == HIT_FWD) { gr_preview_step(id == HIT_FWD ? 1 : -1); gr_panel_damage(p, v->stage); return; }
    if (id == HIT_TRACK) {
        /* Scrubbing holds the picture still; playing goes on after, if it was */
        GrPreviewTransport tr;
        gr_preview_transport(&tr);
        v->was_playing = !tr.paused;
        v->scrubbing = true;
        gr_preview_play(false);
        seek_at(v, x);
        gr_panel_damage(p, v->stage);
        return;
    }
    if (id == HIT_ONE) { zoom_at(v, v->pic.x + v->pic.w * 0.5f, v->pic.y + v->pic.h * 0.5f, 1.0f / (v->zoom > 0.0f ? v->zoom : v->fit)); gr_panel_damage(p, v->stage); return; }
    if (id == HIT_PIC) {
        if (clicks == 2) { v->zoom = 0.0f; gr_panel_damage(p, v->stage); return; }
        v->pic_pan = v->zoom > 0.0f;
        v->pan_px = x;
        v->pan_py = y;
        v->pan_cx = v->cx;
        v->pan_cy = v->cy;
        return;
    }
    if (id != HIT_WAVE) return;
    if (clicks == 2) { go_live(v); return; }
    const GrScope* sc = gr_preview_scope_lock();
    if (sc) {
        if (!v->paused) { v->paused = true; v->right = v->paused_at = (double)gr_scope_written(sc); }
        v->panning = true;
        v->pan_x = x;
        v->pan_right = v->right;
    }
    gr_preview_scope_unlock();
    gr_panel_damage(p, v->stage);
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    if (gr_gradeui_owns(id)) { gr_gradeui_drag(v->grade, p, id, x, y); return; }
    if (id == HIT_TRACK && v->scrubbing) { seek_at(v, x); gr_panel_damage(p, v->stage); return; }
    if (id == HIT_PIC && v->pic_pan && v->zoom > 0.0f) {
        v->cx = v->pan_cx - (x - v->pan_px) / (v->zoom * v->pw);
        v->cy = v->pan_cy - (y - v->pan_py) / (v->zoom * v->ph);
        clamp_picture(v, v->pic);
        gr_panel_damage(p, v->stage);
        return;
    }
    if (id != HIT_WAVE || !v->panning || v->wave.w <= 0.0f) return;
    const GrScope* sc = gr_preview_scope_lock();
    if (sc) {
        v->right = v->pan_right - (double)((x - v->pan_x) / v->wave.w) * v->span * gr_scope_rate(sc);
        if (x != v->pan_x) v->whole = false;
        clamp_view(v, sc);
    }
    gr_preview_scope_unlock();
    gr_panel_damage(p, v->stage);
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)id; (void)x; (void)y; (void)inside;
    gr_gradeui_release(view_of(p)->grade);
    view_of(p)->panning = false;
    view_of(p)->pic_pan = false;
    if (view_of(p)->scrubbing) {
        view_of(p)->scrubbing = false;
        if (view_of(p)->was_playing) gr_preview_play(true);
    }
}

/* The pointer over a picture: its readout follows it */
static void move(GrPanel* p, float x, float y, bool inside) {
    View* v = view_of(p);
    const bool was = v->over && gr_rectf_has(v->pic, v->mx, v->my);
    v->over = inside;
    v->mx = x;
    v->my = y;
    const bool now = inside && gr_rectf_has(v->pic, x, y);
    if (is_picture(v->src.kind) && v->pw > 0 && (was || now)) gr_panel_damage(p, v->pic);
    if (is_picture(v->src.kind) && gr_gradeui_move(v->grade, x, y, now)) gr_panel_damage(p, v->stage);
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    (void)ctrl; (void)shift;
    View* v = view_of(p);
    if (is_picture(v->src.kind) && gr_gradeui_key(v->grade, p, vk)) return true;
    if (v->src.kind == GR_PREVIEW_VIDEO) {
        GrPreviewTransport tr;
        gr_preview_transport(&tr);
        if (!tr.has) return false;
        if (vk == VK_SPACE) gr_preview_play(tr.paused);
        else if (vk == VK_LEFT || vk == VK_RIGHT) gr_preview_step((vk == VK_RIGHT ? 1 : -1) * (shift ? 10 : 1));
        else if (vk == VK_HOME) gr_preview_seek(0);
        else if (vk == VK_END) gr_preview_seek(tr.dur);
        else return false;
        gr_panel_damage(p, v->stage);
        return true;
    }
    if (v->src.kind == GR_PREVIEW_SOUND) {
        if (vk != VK_HOME && vk != VK_END) return false;
        const GrScope* sc = gr_preview_scope_lock();
        if (sc) {
            v->whole = false;
            v->right = vk == VK_HOME ? v->span * gr_scope_rate(sc) : sound_len(sc);
            clamp_view(v, sc);
        }
        gr_preview_scope_unlock();
        gr_panel_damage(p, v->stage);
        return true;
    }
    if (v->src.kind != GR_PREVIEW_AUDIO) return false;
    if (vk == VK_SPACE) {
        if (v->paused) go_live(v);
        else {
            const GrScope* sc = gr_preview_scope_lock();
            if (sc) { v->paused = true; v->right = v->paused_at = (double)gr_scope_written(sc); }
            gr_preview_scope_unlock();
            gr_panel_damage(p, v->stage);
        }
        return true;
    }
    if (vk == VK_END || vk == VK_HOME) { go_live(v); return true; }
    return false;
}
/* ---- A video file's transport -------------------------------------------------------------------- */

/* hh:mm:ss:ff at the file's rate (ff counted at the rate rounded, as editors do) */
static void timecode(int64_t t, double fps, wchar_t* out, int cap) {
    const int r = (int)(fps + 0.5) > 0 ? (int)(fps + 0.5) : 1;
    const int64_t n = (int64_t)((double)t * fps / 1.0e7 + 0.5);       /* the frame's number */
    const int64_t s = n / r;
    swprintf(out, cap, L"%02d:%02d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60), (int)(n % r));
}

#define TRANSPORT_H 40.0f

static void seek_at(View* v, float x) {
    GrPreviewTransport tr;
    gr_preview_transport(&tr);
    if (!tr.has || v->track.w <= 0.0f || tr.dur <= 0) return;
    const double k = fmin(fmax((x - v->track.x) / v->track.w, 0.0), 1.0);
    gr_preview_seek((int64_t)(k * (double)tr.dur));
}

static void draw_transport(View* v, GrUi* ui, GrRectF r, const GrPreviewTransport* tr) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    GrFont* mono = gr_font_get(ui->fonts, GR_FONT_UI, 500, 12.0f * ui->scale);
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.0f * ui->scale);
    if (!mono || !small) return;
    gr_canvas_rect(c, r, GR_RGB(0x131317), 0.0f);
    gr_canvas_rect(c, (GrRectF){ r.x, r.y, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
    const float pad = gr_px(ui, 10.0f), b = gr_px(ui, 26.0f), gap = gr_px(ui, 2.0f);
    const float cy = r.y + r.h * 0.5f;
    float x = r.x + pad;
    gr_icon_button(ui, p, HIT_BACK, (GrRectF){ x, roundf(cy - b * 0.5f), b, b }, GR_ICON_STEP_BACK, false);
    gr_hit_tip(p, L"A frame back (Left; Shift: ten)");
    x += b + gap;
    gr_icon_button(ui, p, HIT_PLAY, (GrRectF){ x, roundf(cy - b * 0.5f), b, b }, tr->paused ? GR_ICON_PLAY : GR_ICON_PAUSE, false);
    gr_hit_tip(p, tr->paused ? L"Play (Space)" : L"Pause (Space)");
    x += b + gap;
    gr_icon_button(ui, p, HIT_FWD, (GrRectF){ x, roundf(cy - b * 0.5f), b, b }, GR_ICON_STEP_FWD, false);
    gr_hit_tip(p, L"A frame on (Right; Shift: ten)");
    x += b + gr_px(ui, 12.0f);
    /* Where it is, how long, which frame */
    wchar_t now[24], len[24], t[64];
    timecode(tr->pos, tr->fps, now, 24);
    timecode(tr->dur, tr->fps, len, 24);
    /* Widths that don't change as the numbers do, so the timeline stays put */
    const float base = roundf(cy + gr_font_cap(mono) * 0.5f);
    gr_text(c, mono, x, base, now, GR_C_TEXT, 0.0f);
    x += gr_font_width(mono, L"00:00:00:00", -1) + gr_px(ui, 2.0f);
    swprintf(t, 64, L"  /  %ls", len);
    x += gr_text(c, small, x, base, t, GR_C_TEXT_FAINT, 0.0f);
    const long long total = (long long)((double)tr->dur * tr->fps / 1.0e7 + 0.5);
    swprintf(t, 64, L"frame %lld \x00B7 %.3g fps", total, tr->fps);
    for (wchar_t* q = t; *q; ++q) if (*q >= L'0' && *q <= L'9') *q = L'0';
    const float fw = gr_font_width(small, t, -1);
    swprintf(t, 64, L"frame %lld \x00B7 %.3g fps", (long long)((double)tr->pos * tr->fps / 1.0e7 + 0.5), tr->fps);
    const bool room = r.w > gr_px(ui, 620.0f);
    if (room) gr_text(c, small, r.x + r.w - pad - gr_font_width(small, t, -1), base, t, GR_C_TEXT_FAINT, 0.0f);
    /* The timeline */
    const float tx = x + gr_px(ui, 16.0f), tw = (room ? r.x + r.w - pad - fw - gr_px(ui, 16.0f) : r.x + r.w - pad) - tx;
    if (tw < gr_px(ui, 40.0f)) { v->track = (GrRectF){ 0 }; return; }
    v->track = (GrRectF){ tx, r.y, tw, r.h };
    gr_hit_add(p, HIT_TRACK, v->track, GR_CURSOR_HAND);
    gr_hit_tip(p, L"Timeline\nClick or drag to go to a moment (Home, End: start and end)");
    const float th = gr_px(ui, 4.0f);
    const float k = tr->dur > 0 ? (float)fmin(fmax((double)tr->pos / (double)tr->dur, 0.0), 1.0) : 0.0f;
    gr_canvas_rect(c, (GrRectF){ tx, roundf(cy - th * 0.5f), tw, th }, GR_RGB(0x2A2A31), th * 0.5f);
    gr_canvas_rect(c, (GrRectF){ tx, roundf(cy - th * 0.5f), roundf(tw * k), th }, GR_C_ACCENT, th * 0.5f);
    const float hx = roundf(tx + tw * k), hh = gr_px(ui, 14.0f), hw = gr_px(ui, 3.0f);
    gr_canvas_rect(c, (GrRectF){ hx - hw * 0.5f, roundf(cy - hh * 0.5f), hw, hh }, GR_C_TEXT, hw * 0.5f);
}

static void centered(GrUi* ui, GrRectF r, const wchar_t* big, const wchar_t* small) {
    GrCanvas* c = ui->canvas;
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, 14.0f * ui->scale);
    GrFont* s = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
    if (!f || !s) return;
    const float cy = r.y + r.h * 0.5f;
    if (big) {
        const float w = fminf(gr_font_width(f, big, -1), r.w - gr_px(ui, 24.0f));
        gr_text(c, f, roundf(r.x + (r.w - w) * 0.5f), roundf(cy - gr_px(ui, 4.0f)), big, GR_C_TEXT_DIM, r.w - gr_px(ui, 24.0f));
    }
    if (small) {
        const float w = fminf(gr_font_width(s, small, -1), r.w - gr_px(ui, 24.0f));
        gr_text(c, s, roundf(r.x + (r.w - w) * 0.5f), roundf(cy + gr_px(ui, big ? 18.0f : 4.0f)), small, GR_C_TEXT_FAINT, r.w - gr_px(ui, 24.0f));
    }
}

static void scene_picture(View* v, GrUi* ui, GrRectF s) {
    GrProduction* P = gr_studio();
    const GrBank* b = P->banks.count ? &P->banks.items[0] : NULL;
    const GrRectF box = { s.x + gr_px(ui, 8.0f), s.y + gr_px(ui, 8.0f), s.w - gr_px(ui, 16.0f), s.h - gr_px(ui, 16.0f) };
    if (!v->src.ext) {
        if (b && (b->program || b->running)) gr_bank_draw(ui, P, b, box, &v->scratch);
        else centered(ui, s, NULL, L"Nothing is live: press Go live in the Scene Composer");
        return;
    }
    const GrScene* sc = gr_scene_get(P, (GrObjId)v->src.ext);
    if (!sc) { centered(ui, s, L"This scene is gone", NULL); return; }
    const GrObjId id = sc->id;
    const size_t layers = sc->layers.count;
    const GrRectF at = gr_scene_fit(box, sc->w, sc->h);
    gr_scene_draw(ui, P, id, at, false, 1.0f, &v->scratch);
    /* Never just black: why there is nothing to see */
    if (v->scratch.count) return;
    if (!layers) { centered(ui, at, L"This scene is empty", L"Add something to it in the Scene Composer"); return; }
    size_t hidden = 0, missing = 0;
    gr_scene_plan(P, id, &v->scratch);
    for (size_t i = 0; i < v->scratch.count; ++i) {
        if (v->scratch.items[i].state & GR_ITEM_MISSING) missing++;
        else if (v->scratch.items[i].state & GR_ITEM_HIDDEN) hidden++;
    }
    wchar_t why[128];
    if (missing && hidden) swprintf(why, 128, L"%zu of its layers have their source missing, the rest are hidden", missing);
    else if (missing) swprintf(why, 128, missing == 1 ? L"The source of its layer isn't connected or can't be found" : L"The sources of its %zu layers aren't connected or can't be found", missing);
    else wcscpy(why, L"All of its layers are hidden: click their eyes in the Scene Composer");
    centered(ui, at, L"Nothing to see in this scene", why);
}

/* A scene, or the bank on air: drawn from the production as it is now, transitions as they move, with the live
   pictures of what is in it */
static void draw_scene(View* v, GrUi* ui, GrRectF s) {
    gr_pictures_begin(GR_VIEW_PREVIEW);
    scene_picture(v, ui, s);
    gr_pictures_end();
}

static void on_pictures(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (v->src.kind == GR_PREVIEW_SCENE && v->panel.shown) gr_panel_damage(&v->panel, v->stage);
}

static void on_studio(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (v->src.kind == GR_PREVIEW_SCENE) { gr_panel_damage(&v->panel, v->stage); gr_panel_damage(&v->panel, v->bar); }
    else if (is_picture(v->src.kind)) gr_panel_damage(&v->panel, v->stage);     /* its grade may have changed */
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    View* v = view_of(p);
    GrCanvas* c = ui->canvas;
    follow(v);
    GrResInfo ri;                                       /* its name and description as they are now */
    bool asio = false;
    if (v->src.res && gr_res_get(v->src.res, &ri)) {
        asio = ri.kind == GR_RES_ASIO;
        wcsncpy(v->src.name, ri.name, 127);
        wcsncpy(v->src.detail, ri.detail, 127);
    }
    const float bar_h = gr_px(ui, 30.0f), pad = gr_px(ui, GR_PAD);
    const GrRectF bar = { body.x, body.y, body.w, bar_h };
    v->bar = bar;
    v->stage = (GrRectF){ body.x, body.y + bar_h, body.w, fmaxf(0.0f, body.h - bar_h) };
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.0f * ui->scale);
    if (!f || !small) return;

    /* The picture first: it may make the stats it is described with */
    int pw = 0, ph = 0;
    ID3D11ShaderResourceView* srv = NULL;
    const bool live = v->src.kind == GR_PREVIEW_SCREEN || v->src.kind == GR_PREVIEW_WINDOW || v->src.kind == GR_PREVIEW_CAMERA || v->src.kind == GR_PREVIEW_VIDEO;
    if (live || v->src.kind == GR_PREVIEW_IMAGE) srv = gr_preview_picture(ui->dev, &pw, &ph);
    GrPreviewStats st;
    gr_preview_stats(&st);

    /* What it is, and how it arrives. Hit regions are recorded again with every drawing, of any part: when the
       bar isn't drawn, the tabs keep the place they were last drawn at */
    const float tabs_w = 0.0f;                          /* the colour tools moved to Processors */
    GrRectF tabs_at = tabs_w > 0.0f ? v->tabs_at : (GrRectF){ 0 };
    if (gr_canvas_visible(c, bar)) {
        tabs_at = (GrRectF){ 0 };
        gr_canvas_rect(c, (GrRectF){ bar.x, bar.y + bar.h - fmaxf(1.0f, gr_px(ui, 1.0f)), bar.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
        wchar_t right[128] = L"";
        if (st.status[0]) swprintf(right, 128, L"%ls", st.status);
        else if ((v->src.kind == GR_PREVIEW_AUDIO || v->src.kind == GR_PREVIEW_SOUND) && st.info[0]) swprintf(right, 128, L"%ls", st.info);
        else if (srv && (v->src.kind == GR_PREVIEW_CAMERA || v->src.kind == GR_PREVIEW_VIDEO)) swprintf(right, 128, L"%ls \x00B7 %.0f fps \x00B7 %ls", st.info[0] ? st.info : L"", st.fps, st.on_card ? L"on the card" : L"through memory");
        else if (srv && live) swprintf(right, 128, L"%d \x00D7 %d \x00B7 %.0f fps \x00B7 %ls", pw, ph, st.fps, st.on_card ? L"on the card" : L"through memory");
        else if (srv) swprintf(right, 128, L"%d \x00D7 %d", pw, ph);
        else if (v->src.kind == GR_PREVIEW_SCENE) {
            GrProduction* P = gr_studio();
            const GrBank* b = P->banks.count ? &P->banks.items[0] : NULL;
            const GrScene* sc = gr_scene_get(P, v->src.ext ? (GrObjId)v->src.ext : b ? (b->running ? b->to : b->program) : 0);
            if (sc) swprintf(right, 128, L"%ls%ls \x00B7 %d \x00D7 %d \x00B7 %.4g fps", b && !v->src.ext && b->running ? L"\x2192 " : L"", sc->name, sc->w, sc->h, sc->fps.den ? (double)sc->fps.num / sc->fps.den : 0.0);
        }
        else if (v->src.kind == GR_PREVIEW_BUS && v->wire.have) swprintf(right, 128, L"%u in \x00B7 %u out \x00B7 %d program%ls", v->wire.info.cfg.in_ch, v->wire.info.cfg.out_ch, v->wire.nprogs, v->wire.nprogs == 1 ? L"" : L"s");
        const float rw = right[0] ? fminf(gr_font_width(small, right, -1), bar.w * 0.55f) : 0.0f;
        const float base = roundf(bar.y + bar.h * 0.5f + gr_font_cap(f) * 0.5f);
        const wchar_t* name = v->src.kind == GR_PREVIEW_NONE ? L"Nothing to preview" : v->src.name;
        /* The colour tools' tabs follow the name, for a picture: the name and detail give way first */
        const bool tabs = srv && is_picture(v->src.kind) && v->grade;
        const float tw = tabs ? tabs_w + gr_px(ui, 12.0f) : 0.0f;
        const float room = bar.w - 2.0f * pad - rw - gr_px(ui, 12.0f) - tw;
        const float nw = gr_text(c, f, bar.x + pad, base, name, v->src.kind == GR_PREVIEW_NONE ? GR_C_TEXT_FAINT : GR_C_TEXT, fmaxf(gr_px(ui, 40.0f), room));
        float dw = 0.0f;
        if (v->src.detail[0] && room - nw - gr_px(ui, 8.0f) > gr_px(ui, 24.0f)) dw = gr_px(ui, 8.0f) + gr_text(c, small, bar.x + pad + nw + gr_px(ui, 8.0f), base, v->src.detail, GR_C_TEXT_FAINT, room - nw - gr_px(ui, 8.0f));
        if (tabs) tabs_at = (GrRectF){ roundf(bar.x + pad + nw + dw + gr_px(ui, 12.0f)), bar.y, tw - gr_px(ui, 12.0f), bar.h - fmaxf(1.0f, gr_px(ui, 1.0f)) };
        if (right[0]) gr_text(c, small, bar.x + bar.w - pad - rw, base, right, st.status[0] ? GR_C_WARN : GR_C_TEXT_FAINT, rw);
    }
    v->tabs_at = tabs_at;
    if (tabs_at.w > 0.0f) gr_gradeui_tabs(v->grade, ui, p, tabs_at);

    const GrRectF s = v->stage;
    if (!gr_canvas_visible(c, s)) return;
    gr_canvas_rect(c, s, GR_RGB(0x0B0B0E), 0.0f);
    const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(s));
    switch (v->src.kind) {
        case GR_PREVIEW_SCREEN:
        case GR_PREVIEW_WINDOW:
        case GR_PREVIEW_CAMERA:
        case GR_PREVIEW_VIDEO:
        case GR_PREVIEW_IMAGE:
            if (srv && pw > 0 && ph > 0) {
                GrPreviewTransport tr;
                gr_preview_transport(&tr);
                GrRectF ps = s;
                if (v->src.kind == GR_PREVIEW_VIDEO && tr.has && s.h > gr_px(ui, TRANSPORT_H * 3.0f)) {
                    const float th = gr_px(ui, TRANSPORT_H);
                    ps.h -= th;
                    draw_transport(v, ui, (GrRectF){ s.x, s.y + s.h - th, s.w, th }, &tr);
                    const GrRectI keep = gr_canvas_clip_push(c, gr_recti_of(ps));
                    show_picture(v, ui, ps, srv, pw, ph, st.frames);
                    gr_canvas_clip(c, keep);
                } else {
                    v->track = (GrRectF){ 0 };
                    show_picture(v, ui, ps, srv, pw, ph, st.frames);
                }
            } else {
                centered(ui, s, NULL, st.status[0] ? st.status : v->src.kind == GR_PREVIEW_SCREEN ? L"Waiting for the screen\x2026" :
                                      v->src.kind == GR_PREVIEW_WINDOW ? L"Waiting for the window to draw\x2026" :
                                      v->src.kind == GR_PREVIEW_CAMERA ? L"Opening the camera\x2026" :
                                      v->src.kind == GR_PREVIEW_VIDEO ? L"Opening the video\x2026" : L"Reading the image\x2026");
            }
            break;
        case GR_PREVIEW_BUS:
            gr_buswire_draw(&v->wire, ui, s);
            if (!v->wire.have) centered(ui, s, L"This bus is gone", NULL);
            break;
        case GR_PREVIEW_AUDIO:
        case GR_PREVIEW_SOUND: {
            const GrScope* sc = gr_preview_scope_lock();
            if (sc) draw_wave(v, ui, s, sc);                    /* a file stopped partway still shows what it got */
            else if (st.status[0]) centered(ui, s, NULL, st.status);
            else centered(ui, s, NULL, v->src.kind == GR_PREVIEW_SOUND ? L"Decoding\x2026" : L"Listening\x2026");
            gr_preview_scope_unlock();
            break;
        }
        case GR_PREVIEW_SCENE:
            draw_scene(v, ui, s);
            break;
        case GR_PREVIEW_OTHER:
            centered(ui, s, v->src.name, asio ? L"An ASIO driver is previewed when a project uses it: opening it takes the device"
                                                         : L"No preview for this kind of source yet");
            break;
        default:
            centered(ui, s, NULL, L"Drag a device, a file or a scene here, or double-click it where it is");
            break;
    }
    if (v->dropping) gr_canvas_frame(c, s, GR_C_ACCENT_SOFT, 0.0f, fmaxf(2.0f, gr_px(ui, 2.0f)), GR_C_ACCENT);
    gr_canvas_clip(c, outer);
}

/* A device, a file or a scene dropped here is shown */
static bool drop(GrPanel* p, const GrDragItem* it, int phase, float x, float y) {
    (void)x; (void)y;
    View* v = view_of(p);
    const bool over = phase == GR_DROP_OVER;
    if (over != v->dropping) { v->dropping = over; gr_panel_damage_all(p); }
    if (phase != GR_DROP_HERE) return over;
    GrPreviewSource s;
    memset(&s, 0, sizeof s);
    bool ok = false;
    if (it->kind == GR_DRAG_RES) ok = gr_preview_of_res(it->res, &s);
    else if (it->kind == GR_DRAG_FILE) ok = gr_preview_of_file(it->path, &s);
    else if (it->kind == GR_DRAG_SCENE) {
        const GrScene* sc = gr_scene_get(gr_studio(), it->scene);
        ok = sc != NULL;
        s.kind = GR_PREVIEW_SCENE;
        s.ext = it->scene;
        wcsncpy(s.name, it->name, 127);
        wcscpy(s.detail, sc && sc->draft_of ? L"preparation" : L"scene");
    }
    if (ok) gr_preview_show(&s);
    return ok;
}

static void visible(GrPanel* p, bool on) {
    (void)on;
    View* v = view_of(p);
    follow(v);
    if (on) gr_panel_damage_all(p);
}

GrPanel* gr_preview_panel_create(void) {
    View* v = (View*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->panel.id = "preview";
    v->panel.title = L"Preview";
    v->panel.ctx = v;
    v->panel.draw = draw;
    v->panel.drop = drop;
    v->panel.visible = visible;
    v->panel.press = press;
    v->panel.drag = drag;
    v->panel.release = release;
    v->panel.wheel = wheel;
    v->panel.key = key;
    v->panel.move = move;
    v->span = SPAN_DEFAULT;
    v->gain = 1.0f;
    v->grade = gr_gradeui_create();
    gr_preview_get(&v->src);
    v->sub = gr_event_subscribe(gr_preview_topic(), on_preview, v);
    v->sub_meter = gr_event_subscribe(gr_buses_topic(), on_meter, v);
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_studio, v);
    v->sub_pictures = gr_event_subscribe(gr_pictures_topic(), on_pictures, v);
    return &v->panel;
}

void gr_preview_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    gr_event_unsubscribe(v->sub);
    gr_event_unsubscribe(v->sub_meter);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_pictures);
    gr_pictures_hide(GR_VIEW_PREVIEW);
    gr_drawlist_free(&v->scratch);
    gr_gradeui_destroy(v->grade);
    if (v->watching) gr_preview_watch(false);
    if (v->bus_watch) gr_buses_watch(false);
    gr_panel_free(p);
    free(v);
}
