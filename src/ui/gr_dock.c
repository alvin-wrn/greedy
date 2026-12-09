#include "ui/gr_dock.h"
#include <string.h>

void gr_dock_init(GrDock* d) {
    memset(d, 0, sizeof(*d));
    d->width_dip = GR_PANEL_W;
    d->hover_tab = -1;
}

static float clamp_width(const GrUi* ui, float px, GrRectF area) {
    const float lo = gr_px(ui, GR_PANEL_MIN_W);
    const float hi = fmaxf(lo, roundf(area.w * 0.45f));
    return GR_CLAMP(px, lo, hi);
}

float gr_dock_width(const GrDock* d, const GrUi* ui, GrRectF area) {
    return clamp_width(ui, roundf(d->width_dip * ui->scale), area);
}

void gr_dock_layout(GrDock* d, GrUi* ui, GrRectF area) {
    const float w = d->floating ? area.w : gr_dock_width(d, ui, area);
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
    /* Tabs from the left; when they don't fit, an equal share each, names cut short */
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    const float x0 = d->rect.x + gr_px(ui, 4.0f), room = fmaxf(0.0f, d->aux.x - gr_px(ui, 4.0f) - x0);
    const int n = GR_CLAMP(d->tabs, 0, GR_DOCK_TABS);
    float nat[GR_DOCK_TABS], want = 0.0f;
    for (int i = 0; i < n; ++i) {
        nat[i] = roundf((f && d->title[i] ? gr_font_width(f, d->title[i], -1) : 60.0f) + gr_px(ui, 24.0f));
        want += nat[i];
    }
    float x = x0;
    for (int i = 0; i < n; ++i) {
        const float tw = want <= room ? nat[i] : floorf(room / (float)n);
        d->tab[i] = (GrRectF){ x, d->rect.y, tw, hh };
        x += tw;
    }
}

GrDockHit gr_dock_hit(const GrDock* d, float x, float y, int* tab) {
    if (tab) *tab = -1;
    if (gr_rectf_has(d->splitter, x, y)) return GR_DOCK_SPLITTER;
    if (gr_rectf_has(d->close, x, y)) return GR_DOCK_CLOSE;
    if (gr_rectf_has(d->aux, x, y)) return GR_DOCK_AUX;
    for (int i = 0; i < GR_CLAMP(d->tabs, 0, GR_DOCK_TABS); ++i)
        if (gr_rectf_has(d->tab[i], x, y)) { if (tab) *tab = i; return GR_DOCK_TAB; }
    if (gr_rectf_has(d->header, x, y)) return GR_DOCK_HEADER;
    if (gr_rectf_has(d->body, x, y)) return GR_DOCK_BODY;
    return GR_DOCK_NONE;
}

void gr_dock_draw(const GrDock* d, GrUi* ui) {
    GrCanvas* c = ui->canvas;
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    if (gr_canvas_visible(c, d->body)) gr_canvas_rect(c, d->body, GR_C_PANEL, 0.0f);
    const bool lit = d->hover == GR_DOCK_SPLITTER || d->dragging;
    if (!d->floating) {
        const GrRectF e = { d->left ? d->rect.x + d->rect.w - (lit ? line * 2.0f : line) : d->rect.x, d->rect.y, lit ? line * 2.0f : line, d->rect.h };
        if (gr_canvas_visible(c, e)) gr_canvas_rect(c, e, lit ? GR_C_ACCENT : GR_C_LINE, 0.0f);
    }
    if (!gr_canvas_visible(c, d->header)) return;
    gr_canvas_rect(c, d->header, GR_C_PANEL, 0.0f);
    gr_canvas_rect(c, (GrRectF){ d->header.x, d->header.y + d->header.h - line, d->header.w, line }, GR_C_LINE, 0.0f);
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    for (int i = 0; f && i < GR_CLAMP(d->tabs, 0, GR_DOCK_TABS); ++i) {
        const GrRectF t = d->tab[i];
        const bool on = i == d->active, hot = d->hover == GR_DOCK_TAB && d->hover_tab == i;
        if (hot && !on) gr_canvas_rect(c, (GrRectF){ t.x + 2.0f, t.y + gr_px(ui, 4.0f), t.w - 4.0f, t.h - gr_px(ui, 8.0f) }, GR_C_HOVER, gr_px(ui, 4.0f));
        const float base = roundf(t.y + t.h * 0.5f + gr_font_cap(f) * 0.5f);
        const GrColor fg = on ? (ui->active ? GR_C_TEXT : GR_C_TEXT_DIM) : hot ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT;
        gr_text(c, f, t.x + gr_px(ui, 12.0f), base, d->title[i] ? d->title[i] : L"", fg, t.w - gr_px(ui, 18.0f));
        /* The panel shown: an accent line under its name */
        if (on) gr_canvas_rect(c, (GrRectF){ t.x + gr_px(ui, 8.0f), t.y + t.h - line * 2.0f, t.w - gr_px(ui, 16.0f), line * 2.0f }, GR_C_ACCENT, line);
    }
    /* Two buttons: the group out into a window (or back), and close the panel shown */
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

void gr_dock_chrome(const GrDock* d, GrRectF out[2]) {
    out[0] = d->header;
    out[1] = d->floating ? (GrRectF){ 0, 0, 0, 0 } : (GrRectF){ d->splitter.x, d->rect.y, d->splitter.w, d->rect.h };
}

void gr_dock_drag(GrDock* d, const GrUi* ui, float mouse_x, GrRectF area) {
    const float edge = mouse_x - d->drag_offset;
    const float w = clamp_width(ui, d->left ? edge - area.x : area.x + area.w - edge, area);
    d->width_dip = w / ui->scale;
}
