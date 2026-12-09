#include "ui/gr_widgets.h"
#include <stdio.h>
#include <wchar.h>

float gr_section(GrUi* ui, float x, float y, float w, const wchar_t* title) {
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_SECTION_PX * ui->scale);
    const float h = gr_px(ui, 22.0f);
    if (f && gr_canvas_visible(ui->canvas, (GrRectF){ x, y, w, h })) {
        const float base = roundf(y + h - gr_px(ui, 7.0f));
        float tw = gr_text(ui->canvas, f, x, base, title, GR_C_TEXT_FAINT, w);
        const float lx = x + tw + gr_px(ui, 8.0f);
        if (lx < x + w)
            gr_canvas_rect(ui->canvas, (GrRectF){ lx, roundf(base - gr_font_cap(f) * 0.5f), x + w - lx, fmaxf(1.0f, gr_px(ui, 1.0f)) },
                           GR_C_LINE, 0.0f);
    }
    return y + h;
}

float gr_row(GrUi* ui, float x, float y, float w, const wchar_t* label, const wchar_t* value) {
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
    const float h = gr_px(ui, 20.0f);
    if (f && gr_canvas_visible(ui->canvas, (GrRectF){ x, y, w, h })) {
        const float base = roundf(y + h * 0.5f + gr_font_cap(f) * 0.5f);
        const float vw = gr_font_width(f, value, -1);
        gr_text(ui->canvas, f, x, base, label, GR_C_TEXT_DIM, w - vw - gr_px(ui, 8.0f));
        gr_text(ui->canvas, f, roundf(x + w - vw), base, value, ui->active ? GR_C_TEXT : GR_C_TEXT_DIM, 0.0f);
    }
    return y + h;
}

float gr_big_value(GrUi* ui, float x, float y, float w, const wchar_t* value, const wchar_t* note, const wchar_t* greedy) {
    GrFont* big = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_VALUE_PX * ui->scale);
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
    const float h = gr_px(ui, 28.0f);
    if (big && small && gr_canvas_visible(ui->canvas, (GrRectF){ x, y, w, h })) {
        const float base = roundf(y + h - gr_px(ui, 7.0f));
        const float gw = greedy ? gr_font_width(small, greedy, -1) : 0.0f;
        const float vw = gr_text(ui->canvas, big, x, base, value, GR_C_TEXT, 0.0f);
        if (note) {
            const float nx = x + vw + gr_px(ui, 5.0f);
            gr_text(ui->canvas, small, nx, base, note, GR_C_TEXT_DIM, x + w - gw - gr_px(ui, 10.0f) - nx);
        }
        /* In the accent: it names the solid part of the graph below */
        if (greedy) gr_text(ui->canvas, small, roundf(x + w - gw), base, greedy, GR_C_ACCENT_HI, 0.0f);
    }
    return y + h;
}

void gr_meter(GrUi* ui, GrRectF r, float total, float greedy) {
    if (!gr_canvas_visible(ui->canvas, r)) return;
    const float rad = r.h * 0.5f;
    gr_canvas_rect(ui->canvas, r, GR_C_TRACK, rad);
    total = GR_CLAMP(total, 0.0f, 1.0f);
    greedy = GR_CLAMP(greedy, 0.0f, total);
    const float tw = roundf(r.w * total), gw = roundf(r.w * greedy);
    if (tw >= 1.0f) gr_canvas_rect(ui->canvas, (GrRectF){ r.x, r.y, fmaxf(tw, r.h), r.h }, GR_C_OTHERS, rad);
    if (gw >= 1.0f) gr_canvas_rect(ui->canvas, (GrRectF){ r.x, r.y, fmaxf(gw, r.h), r.h }, GR_C_GREEDY, rad);
}

void gr_graph(GrUi* ui, GrRectF r, const float* v, const float* g, int n, int cap, float max) {
    GrCanvas* c = ui->canvas;
    if (!gr_canvas_visible(c, r)) return;                 /* off screen: not even built */
    gr_canvas_rect(c, r, GR_C_TRACK, gr_px(ui, 3.0f));
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_rect(c, (GrRectF){ r.x, roundf(r.y + r.h * 0.5f), r.w, line }, GR_RGBA(0xFFFFFF, 0x08), 0.0f);
    if (n <= 0 || cap <= 0) return;
    if (max <= 0.0f) {
        for (int i = 0; i < n; ++i) max = fmaxf(max, v[i]);
        if (max <= 0.0f) max = 1.0f;
        max *= 1.15f;
    }
    /* One column per sample, newest on the right: the rest of the system seen through, its top edge,
       and Greedy's part solid at the foot. At most three rectangles a sample, whatever the size. */
    const float col = r.w / (float)cap;
    const float inner_h = r.h - line;
    float x = r.x + r.w - col * (float)n;
    for (int i = 0; i < n; ++i, x += col) {
        const float x0 = roundf(x), x1 = roundf(x + col);
        if (x1 <= x0) continue;
        const float th = roundf(inner_h * GR_CLAMP(v[i] / max, 0.0f, 1.0f));
        const float gh = g ? fminf(th, roundf(inner_h * GR_CLAMP(g[i] / max, 0.0f, 1.0f))) : 0.0f;
        const float foot = r.y + r.h;
        if (th - gh >= 1.0f) gr_canvas_rect(c, (GrRectF){ x0, foot - th, x1 - x0, th - gh }, GR_C_OTHERS, 0.0f);
        if (gh >= 1.0f)      gr_canvas_rect(c, (GrRectF){ x0, foot - gh, x1 - x0, gh }, GR_C_GREEDY, 0.0f);
        if (th >= 1.0f)      gr_canvas_rect(c, (GrRectF){ x0, foot - th - line, x1 - x0, line }, gh >= th ? GR_C_GREEDY : GR_C_OTHERS_TOP, 0.0f);
    }
}

void gr_fmt_pct(wchar_t* out, int cap, double pct) {
    swprintf(out, (size_t)cap, pct > 0.0 && pct < 9.95 ? L"%.1f%%" : L"%.0f%%", pct);
}

const wchar_t* gr_fmt_size_in(wchar_t* out, int cap, double b, double scale) {
    const double k = 1024.0;
    if (scale >= k * k * k) { swprintf(out, (size_t)cap, L"%.1f", b / (k * k * k)); return L"GB"; }
    if (scale >= k * k)     { swprintf(out, (size_t)cap, L"%.0f", b / (k * k));     return L"MB"; }
    swprintf(out, (size_t)cap, L"%.0f", b / k);
    return L"KB";
}

const wchar_t* gr_fmt_rate_num(wchar_t* out, int cap, double b) {
    const double k = 1024.0;
    if (b >= k * k * k) { swprintf(out, (size_t)cap, L"%.2f", b / (k * k * k)); return L"GB/s"; }
    if (b >= k * k)     { swprintf(out, (size_t)cap, L"%.1f", b / (k * k));     return L"MB/s"; }
    if (b >= k)         { swprintf(out, (size_t)cap, L"%.0f", b / k);           return L"KB/s"; }
    swprintf(out, (size_t)cap, L"%.0f", b);
    return L"B/s";
}
void gr_fmt_bytes(wchar_t* out, int cap, double b) {
    const double k = 1024.0;
    if (b >= k * k * k)      swprintf(out, (size_t)cap, L"%.1f GB", b / (k * k * k));
    else if (b >= k * k)     swprintf(out, (size_t)cap, L"%.0f MB", b / (k * k));
    else if (b >= k)         swprintf(out, (size_t)cap, L"%.0f KB", b / k);
    else                     swprintf(out, (size_t)cap, L"%.0f B", b);
}

void gr_fmt_rate(wchar_t* out, int cap, double b) {
    const double k = 1024.0;
    if (b >= k * k * k)      swprintf(out, (size_t)cap, L"%.2f GB/s", b / (k * k * k));
    else if (b >= k * k)     swprintf(out, (size_t)cap, L"%.1f MB/s", b / (k * k));
    else if (b >= k)         swprintf(out, (size_t)cap, L"%.0f KB/s", b / k);
    else                     swprintf(out, (size_t)cap, L"%.0f B/s", b);
}
