#include "ui/gr_dock.h"
#include <string.h>

void gr_dock_init(GrDock* d) {
    memset(d, 0, sizeof(*d));
    d->width_dip = GR_PANEL_W;
}

static float clamp_width(const GrUi* ui, float px, GrRectF area) {
    const float lo = gr_px(ui, GR_PANEL_MIN_W);
    const float hi = fmaxf(lo, roundf(area.w * 0.6f));
    return GR_CLAMP(px, lo, hi);
}

void gr_dock_layout(GrDock* d, const GrUi* ui, GrRectF area) {
    const float w = d->floating ? area.w : clamp_width(ui, roundf(d->width_dip * ui->scale), area);
    const float hh = gr_px(ui, GR_PANEL_HEADER_H);
    d->rect = (GrRectF){ d->left || d->floating ? area.x : area.x + area.w - w, area.y, w, area.h };
    d->header = (GrRectF){ d->rect.x, d->rect.y, w, hh };
    d->body = (GrRectF){ d->rect.x, d->rect.y + hh, w, fmaxf(0.0f, area.h - hh) };
    const float cb = gr_px(ui, 24.0f);
    d->close = (GrRectF){ d->rect.x + w - cb - gr_px(ui, 4.0f), d->rect.y + roundf((hh - cb) * 0.5f), cb, cb };
    d->aux = (GrRectF){ d->close.x - cb - gr_px(ui, 2.0f), d->close.y, cb, cb };
    const float grip = gr_px(ui, 3.0f);
    const float edge = d->left ? d->rect.x + w : d->rect.x;      /* the side that faces the work */
    d->splitter = d->floating ? (GrRectF){ 0, 0, 0, 0 } : (GrRectF){ edge - grip, d->rect.y, grip * 2.0f, area.h };
    gr_dock_scroll(d, 0.0f);
}

GrDockHit gr_dock_hit(const GrDock* d, float x, float y) {
    if (gr_rectf_has(d->splitter, x, y)) return GR_DOCK_SPLITTER;
    if (gr_rectf_has(d->close, x, y)) return GR_DOCK_CLOSE;
    if (gr_rectf_has(d->aux, x, y)) return GR_DOCK_AUX;
    if (gr_rectf_has(d->header, x, y)) return GR_DOCK_HEADER;
    if (gr_rectf_has(d->body, x, y)) return GR_DOCK_BODY;
    return GR_DOCK_NONE;
}

void gr_dock_draw(const GrDock* d, GrUi* ui, const wchar_t* title) {
    GrCanvas* c = ui->canvas;
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_rect(c, d->rect, GR_C_PANEL, 0.0f);
    const bool lit = d->hover == GR_DOCK_SPLITTER || d->dragging;
    if (!d->floating)
        gr_canvas_rect(c, (GrRectF){ d->left ? d->rect.x + d->rect.w - (lit ? line * 2.0f : line) : d->rect.x, d->rect.y, lit ? line * 2.0f : line, d->rect.h },
                       lit ? GR_C_ACCENT : GR_C_LINE, 0.0f);
    gr_canvas_rect(c, (GrRectF){ d->header.x, d->header.y + d->header.h - line, d->header.w, line }, GR_C_LINE, 0.0f);
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    if (f) {
        const float base = roundf(d->header.y + d->header.h * 0.5f + gr_font_cap(f) * 0.5f);
        const float x = d->header.x + gr_px(ui, 12.0f);
        /* An accent tick before the name: the panel is open and active */
        gr_canvas_rect(c, (GrRectF){ x, roundf(d->header.y + d->header.h * 0.5f - gr_px(ui, 6.0f)), gr_px(ui, 2.0f), gr_px(ui, 12.0f) },
                       GR_C_ACCENT, gr_px(ui, 1.0f));
        gr_text(c, f, x + gr_px(ui, 9.0f), base, title, ui->active ? GR_C_TEXT : GR_C_TEXT_DIM, d->aux.x - x - gr_px(ui, 12.0f));
    }
    /* Two buttons: out into a window (or back), and close */
    const struct { GrRectF r; GrDockHit id; GrIconId icon; int px; } b[2] = {
        { d->aux, GR_DOCK_AUX, d->floating ? GR_ICON_DOCK : GR_ICON_UNDOCK, (int)gr_px(ui, 10.0f) },
        { d->close, GR_DOCK_CLOSE, GR_ICON_CLOSE, (int)gr_px(ui, 8.0f) },
    };
    for (int i = 0; i < 2; ++i) {
        const bool hot = d->hover == b[i].id && (d->press == GR_DOCK_NONE || d->press == b[i].id);
        if (hot) gr_canvas_rect(c, b[i].r, d->press == b[i].id ? GR_C_PRESS : GR_C_HOVER, gr_px(ui, 5.0f));
        GrAtlasSlot s;
        const int px = b[i].px;
        if (gr_icon(ui->icons, b[i].icon, px, &s))
            gr_canvas_mask(c, (int)(b[i].r.x + roundf((b[i].r.w - (float)px) * 0.5f)), (int)(b[i].r.y + roundf((b[i].r.h - (float)px) * 0.5f)),
                           s, hot ? GR_C_TEXT : GR_C_TEXT_DIM);
    }
}

void gr_dock_chrome(const GrDock* d, const GrUi* ui, GrRectF out[3]) {
    const float sb = gr_px(ui, 12.0f);
    out[0] = d->header;
    out[1] = d->splitter;
    out[2] = (GrRectF){ d->rect.x + d->rect.w - sb, d->body.y, sb, d->body.h };
}

void gr_dock_draw_scrollbar(const GrDock* d, GrUi* ui) {
    if (d->content_h <= d->body.h + 0.5f) return;
    const float w = gr_px(ui, 4.0f), m = gr_px(ui, 3.0f);
    const float track = d->body.h - m * 2.0f;
    const float th = fmaxf(gr_px(ui, 24.0f), track * d->body.h / d->content_h);
    const float ty = d->body.y + m + (track - th) * (d->scroll / (d->content_h - d->body.h));
    gr_canvas_rect(ui->canvas, (GrRectF){ d->body.x + d->body.w - w - m, roundf(ty), w, roundf(th) },
                   d->hover == GR_DOCK_BODY ? GR_RGBA(0xFFFFFF, 0x40) : GR_RGBA(0xFFFFFF, 0x22), w * 0.5f);
}

bool gr_dock_scroll(GrDock* d, float dy) {
    const float max = fmaxf(0.0f, d->content_h - d->body.h);
    const float s = GR_CLAMP(roundf(d->scroll + dy), 0.0f, max);
    const bool moved = s != d->scroll;
    d->scroll = s;
    return moved;
}

void gr_dock_drag(GrDock* d, const GrUi* ui, float mouse_x, GrRectF area) {
    const float edge = mouse_x - d->drag_offset;              /* where the inner edge goes */
    const float w = clamp_width(ui, d->left ? edge - area.x : area.x + area.w - edge, area);
    d->width_dip = w / ui->scale;
}
