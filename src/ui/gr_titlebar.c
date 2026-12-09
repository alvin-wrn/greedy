#include "ui/gr_titlebar.h"
#include "ui/gr_anim.h"


void gr_titlebar_layout(GrTitlebar* t, const GrUi* ui, float width) {
    t->height = gr_px(ui, GR_TITLEBAR_DIP);
    t->width = width;
    t->button_w = gr_px(ui, GR_CAPTION_W);
    t->logo_size = gr_px(ui, GR_LOGO);
    t->logo_x = gr_px(ui, 11.0f);
    t->menu_w = t->logo_x * 2.0f + t->logo_size;
}

GrRectF gr_titlebar_button(const GrTitlebar* t, GrTitleHit b) {
    int k = b == GR_TITLE_CLOSE ? 0 : b == GR_TITLE_MAX ? 1 : b == GR_TITLE_MIN ? 2 : -1;
    if (k < 0) return (GrRectF){ 0, 0, 0, 0 };
    return (GrRectF){ t->width - t->button_w * (float)(k + 1), 0.0f, t->button_w, t->height };
}

GrTitleHit gr_titlebar_hit(const GrTitlebar* t, float x, float y) {
    if (y < 0.0f || y >= t->height || x < 0.0f || x >= t->width) return GR_TITLE_NONE;
    static const GrTitleHit buttons[] = { GR_TITLE_CLOSE, GR_TITLE_MAX, GR_TITLE_MIN };
    for (size_t i = 0; i < GR_COUNT(buttons); ++i)
        if (gr_rectf_has(gr_titlebar_button(t, buttons[i]), x, y)) return buttons[i];
    if (x < t->menu_w) return GR_TITLE_MENU;
    return GR_TITLE_CAPTION;
}

static void draw_icon(GrUi* ui, GrIconId id, GrRectF area, GrColor color) {
    int px = (int)gr_px(ui, GR_CAPTION_ICON);
    GrAtlasSlot s;
    if (!gr_icon(ui->icons, id, px, &s)) return;
    int x = (int)(area.x + (area.w - (float)px) * 0.5f);
    int y = (int)(area.y + (area.h - (float)px) * 0.5f);
    gr_canvas_mask(ui->canvas, x, y, s, color);
}

bool gr_titlebar_draw(GrTitlebar* t, GrUi* ui) {
    GrCanvas* c = ui->canvas;
    const float h = t->height, w = t->width;
    gr_canvas_rect(c, (GrRectF){ 0, 0, w, h }, GR_C_CHROME, 0.0f);

    /* Logo and title */
    const float k = ui->active ? 1.0f : 0.55f;
    GrAtlasSlot logo;
    const float ly = roundf((h - t->logo_size) * 0.5f);
    if (gr_icon(ui->icons, GR_ICON_LOGO, (int)t->logo_size, &logo))
        gr_canvas_mask(c, (int)t->logo_x, (int)ly, logo, gr_color_alpha(GR_C_ACCENT, k));
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_TITLE_PX * ui->scale);
    if (f && t->title) {
        /* Centred on the window when there is room, otherwise in the space the menus leave */
        const float base = roundf(h * 0.5f + gr_font_cap(f) * 0.5f);
        const float lo = fmaxf(t->text_x0, t->logo_x + t->logo_size) + gr_px(ui, 16.0f);
        const float hi = gr_titlebar_button(t, GR_TITLE_MIN).x - gr_px(ui, 16.0f);
        const float tw = gr_font_width(f, t->title, -1);
        float x = roundf((w - tw) * 0.5f);
        if (x < lo) x = lo;
        if (hi - x >= gr_px(ui, 40.0f))
            gr_text(c, f, x, base, t->title, ui->active ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT, hi - x);
    }

    /* Caption buttons: the hover shows as a rounded plate inside the button, but the whole button,
       up to the edge of the screen when maximised, takes the click */
    static const GrTitleHit ids[3] = { GR_TITLE_MIN, GR_TITLE_MAX, GR_TITLE_CLOSE };
    bool moving = false;
    for (int i = 0; i < 3; ++i) {
        const GrTitleHit b = ids[i];
        const bool hot = t->hover == b && (t->press == GR_TITLE_NONE || t->press == b);
        const float target = hot ? 1.0f : 0.0f;
        if (ui->reduced_motion) t->fade[i] = target;
        else moving |= gr_anim_to(&t->fade[i], target, ui->dt, target > t->fade[i] ? GR_HOVER_IN_S : GR_HOVER_OUT_S);
        const float e = gr_ease(t->fade[i]);
        const GrRectF r = gr_titlebar_button(t, b);
        const bool close = b == GR_TITLE_CLOSE;
        const bool pressed = t->press == b && t->hover == b;
        if (e > 0.0f) {
            const float ix = gr_px(ui, 3.0f), iy = gr_px(ui, 4.0f);
            GrRectF plate = { r.x + ix, r.y + iy, r.w - ix * 2.0f, r.h - iy * 2.0f };
            GrColor fill = close ? (pressed ? GR_C_CLOSE_PRESS : GR_C_CLOSE) : (pressed ? GR_C_PRESS : GR_C_HOVER);
            gr_canvas_rect(c, plate, gr_color_alpha(fill, e), gr_px(ui, 5.0f));
        }
        GrColor ic = ui->active ? GR_C_TEXT : GR_C_TEXT_FAINT;
        if (close) ic = gr_color_mix(ic, GR_RGB(0xFFFFFF), e);
        GrIconId icon = b == GR_TITLE_MIN ? GR_ICON_MINIMIZE : b == GR_TITLE_CLOSE ? GR_ICON_CLOSE
                      : t->maximized ? GR_ICON_RESTORE : GR_ICON_MAXIMIZE;
        draw_icon(ui, icon, r, ic);
    }
    return moving;
}
