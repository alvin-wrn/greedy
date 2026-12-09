#include "ui/gr_dock.h"
#include <string.h>

void gr_dock_init(GrDock* d) {
    memset(d, 0, sizeof(*d));
    d->hover_tab = -1;
}

void gr_dock_layout(GrDock* d, GrUi* ui, GrRectF r) {
    const float hh = fminf(gr_px(ui, GR_PANEL_HEADER_H), r.h);
    d->rect = r;
    d->header = (GrRectF){ r.x, r.y, r.w, hh };
    d->body = (GrRectF){ r.x, r.y + hh, r.w, fmaxf(0.0f, r.h - hh) };
    const float cb = gr_px(ui, 24.0f);
    d->close = (GrRectF){ r.x + r.w - cb - gr_px(ui, 4.0f), r.y + roundf((hh - cb) * 0.5f), cb, cb };
    d->aux = (GrRectF){ d->close.x - cb - gr_px(ui, 2.0f), d->close.y, cb, cb };
    /* Tabs from the left; when they don't fit, an equal share each, names cut short */
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    const float x0 = r.x + gr_px(ui, 4.0f), room = fmaxf(0.0f, d->aux.x - gr_px(ui, 4.0f) - x0);
    const int n = GR_CLAMP(d->tabs, 0, GR_DOCK_TABS);
    float nat[GR_DOCK_TABS], want = 0.0f;
    for (int i = 0; i < n; ++i) {
        nat[i] = roundf((f && d->title[i] ? gr_font_width(f, d->title[i], -1) : 60.0f) + gr_px(ui, 24.0f));
        want += nat[i];
    }
    float x = x0;
    for (int i = 0; i < n; ++i) {
        const float tw = want <= room ? nat[i] : floorf(room / (float)n);
        d->tab[i] = (GrRectF){ x, r.y, tw, hh };
        x += tw;
    }
}

GrDockHit gr_dock_hit(const GrDock* d, float x, float y, int* tab) {
    if (tab) *tab = -1;
    if (!gr_rectf_has(d->rect, x, y)) return GR_DOCK_NONE;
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