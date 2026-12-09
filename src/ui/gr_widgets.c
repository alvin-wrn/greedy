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

float gr_big_value(GrUi* ui, float x, float y, float w, const wchar_t* value, const wchar_t* unit, const wchar_t* right) {
    GrFont* big = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_VALUE_PX * ui->scale);
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
    const float h = gr_px(ui, 28.0f);
    if (big && small && gr_canvas_visible(ui->canvas, (GrRectF){ x, y, w, h })) {
        const float base = roundf(y + h - gr_px(ui, 7.0f));
        float vw = gr_text(ui->canvas, big, x, base, value, GR_C_TEXT, 0.0f);
        if (unit) gr_text(ui->canvas, small, x + vw + gr_px(ui, 5.0f), base, unit, GR_C_TEXT_DIM, 0.0f);
        if (right) {
            const float rw = gr_font_width(small, right, -1);
            gr_text(ui->canvas, small, roundf(x + w - rw), base, right, GR_C_TEXT_DIM, 0.0f);
        }
    }
    return y + h;
}

void gr_meter(GrUi* ui, GrRectF r, float frac, GrColor color) {
    if (!gr_canvas_visible(ui->canvas, r)) return;
    const float rad = r.h * 0.5f;
    gr_canvas_rect(ui->canvas, r, GR_C_TRACK, rad);
    const float fw = roundf(r.w * GR_CLAMP(frac, 0.0f, 1.0f));
    if (fw >= 1.0f) gr_canvas_rect(ui->canvas, (GrRectF){ r.x, r.y, fmaxf(fw, r.h), r.h }, color, rad);
}

void gr_graph(GrUi* ui, GrRectF r, const float* v, int n, int cap, float max, GrColor fill, GrColor top,
              const float* v2, GrColor line2) {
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
    /* One column per sample, newest on the right. Each column is one rectangle, so a graph is about
       as many shapes as it has samples, whatever its size. */
    const float col = r.w / (float)cap;
    const float inner_h = r.h - line;
    float x = r.x + r.w - col * (float)n;
    float prev_y2 = 0.0f;
    for (int i = 0; i < n; ++i, x += col) {
        const float hgt = roundf(inner_h * GR_CLAMP(v[i] / max, 0.0f, 1.0f));
        const float x0 = roundf(x), x1 = roundf(x + col);
        if (hgt >= 1.0f && x1 > x0) {
            gr_canvas_rect(c, (GrRectF){ x0, r.y + r.h - hgt, x1 - x0, hgt }, fill, 0.0f);
            gr_canvas_rect(c, (GrRectF){ x0, r.y + r.h - hgt - line, x1 - x0, line }, top, 0.0f);
        }
        if (v2) {
            const float y2 = r.y + r.h - line - inner_h * GR_CLAMP(v2[i] / max, 0.0f, 1.0f);
            if (i > 0) gr_canvas_line(c, x - col * 0.5f, prev_y2, x + col * 0.5f, y2, line * 1.2f, line2);
            prev_y2 = y2;
        }
    }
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
