#include "ui/gr_preview_panel.h"
#include "base/gr_clock.h"
#include "base/gr_events.h"
#include "media/gr_preview.h"
#include "ui/gr_buswire.h"
#include "ui/gr_controls.h"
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
} View;

enum { HIT_LIVE = 1, HIT_WAVE };
#define SPAN_DEFAULT 4.0
#define SPAN_MIN     0.002                 /* 2 ms: single samples, joined */

static View* view_of(GrPanel* p) { return (View*)p->ctx; }

/* What it keeps going while it can be seen: pictures, and the bus' levels when it shows a bus */
static void follow(View* v) {
    const bool on = v->panel.shown;
    if (on != v->watching) { v->watching = on; gr_preview_watch(on); }
    const bool bus = on && v->src.kind == GR_PREVIEW_BUS;
    if (bus != v->bus_watch) { v->bus_watch = bus; gr_buses_watch(bus); }
}

static void on_preview(void* ctx, const GrEvent* e) {
    View* v = (View*)ctx;
    if (e->a == GR_PREVIEW_SOURCE) {
        gr_preview_get(&v->src);
        v->paused = v->panning = false;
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
    const double keep = gr_scope_seconds(sc);
    if (v->span <= 0.0) v->span = SPAN_DEFAULT;
    if (v->gain < 1.0f) v->gain = 1.0f;
    if (v->span > keep) v->span = keep;

    /* Tools along the top: back to the present, and what the view is set to */
    const float pad = gr_px(ui, GR_PAD), bar_h = gr_px(ui, 34.0f), bh = gr_px(ui, 24.0f);
    const float by = s.y + roundf((bar_h - bh) * 0.5f);
    const wchar_t* lb = v->paused ? L"Back to live" : L"Live";
    const float bw = gr_button_width(ui, lb, GR_ICON_COUNT);
    gr_button(ui, p, HIT_LIVE, (GrRectF){ s.x + pad, by, bw, bh }, lb, GR_ICON_COUNT, v->paused, v->paused);
    wchar_t t[160];
    const double sp = v->span;
    swprintf(t, 160, L"%.*f %ls across  \x00B7  amplitude \x00D7%.*f (%+.0f dB)  \x00B7  %.0f s of history",
             sp < 0.1 ? 1 : 2, sp < 1.0 ? sp * 1000.0 : sp, sp < 1.0 ? L"ms" : L"s",
             v->gain < 10.0f ? 1 : 0, v->gain, db_of(v->gain), keep);
    const float base = roundf(s.y + bar_h * 0.5f + gr_font_cap(small) * 0.5f);
    gr_text(c, small, s.x + pad + bw + gr_px(ui, 12.0f), base, t, GR_C_TEXT_DIM, s.w * 0.6f);
    const wchar_t* hint = L"Wheel: time  \x00B7  Shift+wheel: amplitude  \x00B7  Drag: look back  \x00B7  Space: pause";
    const float hw = gr_font_width(small, hint, -1);
    if (hw < s.w * 0.38f) gr_text(c, small, s.x + s.w - pad - hw, base, hint, GR_C_TEXT_FAINT, 0.0f);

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
                const float rt = roundf(mid - half * r), rb = roundf(mid + half * r);
                if (rb - rt >= one) gr_canvas_rect(c, (GrRectF){ x, rt, 1.0f, rb - rt }, GR_C_ACCENT_HI, 0.0f);
            }
        }
        /* The last 300 ms at the right edge: peak and RMS in dBFS */
        GrScopeSpan last;
        if (lh >= gr_px(ui, 14.0f) && gr_scope_span(sc, ch, right - rate * 0.3, right, &last)) {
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

static void clamp_view(View* v, const GrScope* sc) {
    const double rate = gr_scope_rate(sc), w = (double)gr_scope_written(sc), o = (double)gr_scope_oldest(sc);
    const double keep = gr_scope_seconds(sc);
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
    if (v->src.kind != GR_PREVIEW_AUDIO || !gr_rectf_has(v->wave, x, y)) return false;
    const GrScope* sc = gr_preview_scope_lock();
    if (sc) {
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

static void go_live(View* v) {
    v->paused = v->panning = false;
    gr_panel_damage(&v->panel, v->stage);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)y; (void)shift; (void)ctrl;
    View* v = view_of(p);
    if (id == HIT_LIVE) { go_live(v); return; }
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
    (void)y;
    View* v = view_of(p);
    if (id != HIT_WAVE || !v->panning || v->wave.w <= 0.0f) return;
    const GrScope* sc = gr_preview_scope_lock();
    if (sc) {
        v->right = v->pan_right - (double)((x - v->pan_x) / v->wave.w) * v->span * gr_scope_rate(sc);
        clamp_view(v, sc);
    }
    gr_preview_scope_unlock();
    gr_panel_damage(p, v->stage);
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)id; (void)x; (void)y; (void)inside;
    view_of(p)->panning = false;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    (void)ctrl; (void)shift;
    View* v = view_of(p);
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

    /* What it is, and how it arrives */
    if (gr_canvas_visible(c, bar)) {
        gr_canvas_rect(c, (GrRectF){ bar.x, bar.y + bar.h - fmaxf(1.0f, gr_px(ui, 1.0f)), bar.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
        wchar_t right[128] = L"";
        if (st.status[0]) swprintf(right, 128, L"%ls", st.status);
        else if (v->src.kind == GR_PREVIEW_AUDIO && st.info[0]) swprintf(right, 128, L"%ls", st.info);
        else if (srv && (v->src.kind == GR_PREVIEW_CAMERA || v->src.kind == GR_PREVIEW_VIDEO)) swprintf(right, 128, L"%ls \x00B7 %.0f fps \x00B7 %ls", st.info[0] ? st.info : L"", st.fps, st.on_card ? L"on the card" : L"through memory");
        else if (srv && live) swprintf(right, 128, L"%d \x00D7 %d \x00B7 %.0f fps \x00B7 %ls", pw, ph, st.fps, st.on_card ? L"on the card" : L"through memory");
        else if (srv) swprintf(right, 128, L"%d \x00D7 %d", pw, ph);
        else if (v->src.kind == GR_PREVIEW_BUS && v->wire.have) swprintf(right, 128, L"%u in \x00B7 %u out \x00B7 %d program%ls", v->wire.info.cfg.in_ch, v->wire.info.cfg.out_ch, v->wire.nprogs, v->wire.nprogs == 1 ? L"" : L"s");
        const float rw = right[0] ? fminf(gr_font_width(small, right, -1), bar.w * 0.55f) : 0.0f;
        const float base = roundf(bar.y + bar.h * 0.5f + gr_font_cap(f) * 0.5f);
        const wchar_t* name = v->src.kind == GR_PREVIEW_NONE ? L"Nothing to preview" : v->src.name;
        const float nw = gr_text(c, f, bar.x + pad, base, name, v->src.kind == GR_PREVIEW_NONE ? GR_C_TEXT_FAINT : GR_C_TEXT, bar.w - 2.0f * pad - rw - gr_px(ui, 12.0f));
        if (v->src.detail[0]) gr_text(c, small, bar.x + pad + nw + gr_px(ui, 8.0f), base, v->src.detail, GR_C_TEXT_FAINT, bar.w - 3.0f * pad - nw - rw - gr_px(ui, 12.0f));
        if (right[0]) gr_text(c, small, bar.x + bar.w - pad - rw, base, right, st.status[0] ? GR_C_WARN : GR_C_TEXT_FAINT, rw);
    }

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
                /* Fitted whole, centered, on whole pixels */
                const float k = fminf(s.w / (float)pw, s.h / (float)ph);
                const float w = roundf((float)pw * k), h = roundf((float)ph * k);
                gr_canvas_image(c, (GrRectF){ roundf(s.x + (s.w - w) * 0.5f), roundf(s.y + (s.h - h) * 0.5f), w, h }, srv, (GrRectF){ 0.0f, 0.0f, 1.0f, 1.0f }, 1.0f);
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
        case GR_PREVIEW_AUDIO: {
            const GrScope* sc = gr_preview_scope_lock();
            if (st.status[0]) centered(ui, s, NULL, st.status);
            else if (sc) draw_wave(v, ui, s, sc);
            else centered(ui, s, NULL, L"Listening\x2026");
            gr_preview_scope_unlock();
            break;
        }
        case GR_PREVIEW_OTHER:
            centered(ui, s, v->src.name, asio ? L"An ASIO driver is previewed when a project uses it: opening it takes the device"
                                                         : L"No preview for this kind of source yet");
            break;
        default:
            centered(ui, s, NULL, L"Double-click a source in the I/O or Media Browser to see it here");
            break;
    }
    gr_canvas_clip(c, outer);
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
    v->panel.visible = visible;
    v->panel.press = press;
    v->panel.drag = drag;
    v->panel.release = release;
    v->panel.wheel = wheel;
    v->panel.key = key;
    v->span = SPAN_DEFAULT;
    v->gain = 1.0f;
    gr_preview_get(&v->src);
    v->sub = gr_event_subscribe(gr_preview_topic(), on_preview, v);
    v->sub_meter = gr_event_subscribe(gr_buses_topic(), on_meter, v);
    return &v->panel;
}

void gr_preview_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    gr_event_unsubscribe(v->sub);
    gr_event_unsubscribe(v->sub_meter);
    if (v->watching) gr_preview_watch(false);
    if (v->bus_watch) gr_buses_watch(false);
    gr_panel_free(p);
    free(v);
}
