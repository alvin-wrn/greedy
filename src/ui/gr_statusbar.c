#include "ui/gr_statusbar.h"

float gr_statusbar_height(const GrUi* ui) { return gr_px(ui, GR_STATUSBAR_DIP); }

static float item_width(const GrStatusItem* it, GrFont* f, const GrUi* ui) {
    float w = gr_font_width(f, it->text, -1);
    if (it->dot) w += gr_px(ui, 12.0f);
    return w;
}

void gr_statusbar_draw(const GrStatusbar* s, GrUi* ui, GrRectF r) {
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, r, GR_C_CHROME, 0.0f);
    gr_canvas_rect(c, (GrRectF){ r.x, r.y, r.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_STATUS_PX * ui->scale);
    if (!f || !s->count) return;

    const float pad = gr_px(ui, 12.0f), gap = gr_px(ui, 22.0f);
    /* Leave out the least important items until the rest fit */
    bool shown[64] = { false };
    const int n = GR_MIN(s->count, 64);
    float total = pad * 2.0f;
    int visible = 0;
    for (int i = 0; i < n; ++i) { if (!s->items[i].text[0]) continue; shown[i] = true; total += item_width(&s->items[i], f, ui); visible++; }
    total += gap * (float)GR_MAX(visible - 1, 0);
    while (total > r.w && visible > 0) {
        int worst = -1;
        for (int i = 0; i < n; ++i)
            if (shown[i] && (worst < 0 || s->items[i].priority > s->items[worst].priority)) worst = i;
        shown[worst] = false;
        total -= item_width(&s->items[worst], f, ui) + (visible > 1 ? gap : 0.0f);
        visible--;
    }

    const float base = roundf(r.y + r.h * 0.5f + gr_font_cap(f) * 0.5f);
    const float dot = gr_px(ui, 6.0f);
    float left = r.x + pad, right = r.x + r.w - pad;
    for (int i = 0; i < n; ++i) {
        const GrStatusItem* it = &s->items[i];
        if (!shown[i]) continue;
        const float w = item_width(it, f, ui);
        float x;
        if (it->side == GR_STATUS_LEFT) { x = left; left += w + gap; }
        else { right -= w; x = right; right -= gap; }
        if (it->dot) {
            gr_canvas_rect(c, (GrRectF){ x, roundf(r.y + (r.h - dot) * 0.5f), dot, dot }, it->dot, dot * 0.5f);
            x += gr_px(ui, 12.0f);
        }
        gr_text(c, f, x, base, it->text, ui->active ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT, 0.0f);
    }
}
