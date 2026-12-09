#include "ui/gr_menu.h"
#include <stdlib.h>
#include <string.h>

static GrFont* menu_font(const GrUi* ui) { return gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_MENU_PX * ui->scale); }

bool gr_menubar_init(GrMenuBar* b, const GrMenu* menus, int count) {
    memset(b, 0, sizeof(*b));
    b->menus = menus;
    b->count = count;
    b->x = (float*)calloc((size_t)(count ? count : 1), sizeof(float));
    b->w = (float*)calloc((size_t)(count ? count : 1), sizeof(float));
    b->hover = b->open = b->hot = -1;
    return b->x && b->w;
}

void gr_menubar_free(GrMenuBar* b) {
    free(b->x);
    free(b->w);
    memset(b, 0, sizeof(*b));
}

void gr_menubar_layout(GrMenuBar* b, const GrUi* ui, float x, float y, float h) {
    GrFont* f = menu_font(ui);
    const float pad = gr_px(ui, 9.0f);
    b->y = y;
    b->h = h;
    b->pad = pad;
    for (int i = 0; i < b->count; ++i) {
        b->x[i] = x;
        b->w[i] = roundf((f ? gr_font_width(f, b->menus[i].label, -1) : 30.0f) + pad * 2.0f);
        x += b->w[i];
    }
    b->end = x;
    b->item_h = gr_px(ui, GR_MENU_ITEM_H);
    b->sep_h = gr_px(ui, 9.0f);
}

int gr_menubar_hit(const GrMenuBar* b, float x, float y) {
    if (y < b->y || y >= b->y + b->h) return -1;
    for (int i = 0; i < b->count; ++i)
        if (x >= b->x[i] && x < b->x[i] + b->w[i]) return i;
    return -1;
}

GrRectF gr_menubar_rect(const GrMenuBar* b) {
    if (!b->count) return (GrRectF){ 0, 0, 0, 0 };
    return (GrRectF){ b->x[0], b->y, b->end - b->x[0], b->h };
}

void gr_menubar_draw(const GrMenuBar* b, GrUi* ui) {
    GrFont* f = menu_font(ui);
    if (!f) return;
    const float iy = gr_px(ui, 4.0f);
    const float base = roundf(b->y + b->h * 0.5f + gr_font_cap(f) * 0.5f);
    for (int i = 0; i < b->count; ++i) {
        const bool lit = b->open == i || (b->open < 0 && b->hover == i);
        if (lit) {
            GrRectF plate = { b->x[i], b->y + iy, b->w[i], b->h - iy * 2.0f };
            gr_canvas_rect(ui->canvas, plate, b->open == i ? GR_C_ACCENT_SOFT : GR_C_HOVER, gr_px(ui, 5.0f));
        }
        GrColor c = ui->active ? (lit ? GR_C_TEXT : GR_C_TEXT_DIM) : GR_C_TEXT_FAINT;
        gr_text(ui->canvas, f, b->x[i] + b->pad, base, b->menus[i].label, c, 0.0f);
    }
}

/* ---- Drop-down ----------------------------------------------------------------------------------- */

static bool enabled(const GrMenuItem* it, GrMenuStateFn st, void* ctx, bool* checked) {
    *checked = false;
    if (!it->label) return false;
    return st ? st(ctx, it->cmd, checked) : true;
}

static float item_height(const GrMenuBar* b, const GrMenuItem* it) { return it->label ? b->item_h : b->sep_h; }

void gr_menu_open(GrMenuBar* b, const GrUi* ui, int index, bool keyboard, GrMenuStateFn st, void* ctx) {
    if (index < 0 || index >= b->count) { gr_menu_close(b); return; }
    const GrMenu* m = &b->menus[index];
    GrFont* f = menu_font(ui);
    const float left = gr_px(ui, 30.0f), right = gr_px(ui, 16.0f), gap = gr_px(ui, 36.0f), vpad = gr_px(ui, 5.0f);
    float label_w = 0.0f, key_w = 0.0f, h = vpad * 2.0f;
    for (int i = 0; i < m->count; ++i) {
        const GrMenuItem* it = &m->items[i];
        h += item_height(b, it);
        if (!it->label || !f) continue;
        label_w = fmaxf(label_w, gr_font_width(f, it->label, -1));
        if (it->shortcut) key_w = fmaxf(key_w, gr_font_width(f, it->shortcut, -1));
    }
    const float w = fmaxf(gr_px(ui, GR_MENU_MIN_W), roundf(left + label_w + (key_w > 0.0f ? gap + key_w : 0.0f) + right));
    b->open = index;
    b->keyboard = keyboard;
    b->drop = (GrRectF){ b->x[index], b->y + b->h + gr_px(ui, 1.0f), w, roundf(h) };
    b->hot = -1;
    if (keyboard) {
        for (int i = 0; i < m->count; ++i) {
            bool chk;
            if (enabled(&m->items[i], st, ctx, &chk)) { b->hot = i; break; }
        }
    }
}

void gr_menu_close(GrMenuBar* b) {
    b->open = -1;
    b->hot = -1;
    b->keyboard = false;
}

int gr_menu_hit(const GrMenuBar* b, float x, float y) {
    if (b->open < 0 || !gr_rectf_has(b->drop, x, y)) return -1;
    const GrMenu* m = &b->menus[b->open];
    float total = 0.0f;
    for (int i = 0; i < m->count; ++i) total += item_height(b, &m->items[i]);
    float y0 = b->drop.y + roundf((b->drop.h - total) * 0.5f);     /* after the top padding */
    for (int i = 0; i < m->count; ++i) {
        const float ih = item_height(b, &m->items[i]);
        if (y >= y0 && y < y0 + ih) return m->items[i].label ? i : -1;
        y0 += ih;
    }
    return -1;
}

GrRectF gr_menu_damage(const GrMenuBar* b, const GrUi* ui) {
    if (b->open < 0) return (GrRectF){ 0, 0, 0, 0 };
    const float s = gr_px(ui, 14.0f);
    return (GrRectF){ b->drop.x - s, b->drop.y - s, b->drop.w + s * 2.0f, b->drop.h + s * 2.0f };
}

void gr_menu_draw(const GrMenuBar* b, GrUi* ui, GrMenuStateFn st, void* ctx) {
    if (b->open < 0) return;
    GrCanvas* c = ui->canvas;
    const GrMenu* m = &b->menus[b->open];
    const GrRectF r = b->drop;
    const float radius = gr_px(ui, 8.0f);
    /* A soft shadow: a few widening, fainter plates */
    for (int i = 4; i >= 1; --i) {
        const float s = gr_px(ui, 3.0f) * (float)i;
        GrRectF sh = { r.x - s, r.y - s + gr_px(ui, 3.0f), r.w + s * 2.0f, r.h + s * 2.0f };
        gr_canvas_rect(c, sh, GR_RGBA(0x000000, 0x16), radius + s);
    }
    gr_canvas_frame(c, r, GR_C_POPUP, radius, fmaxf(1.0f, gr_px(ui, 1.0f)), GR_C_POPUP_LINE);

    GrFont* f = menu_font(ui);
    if (!f) return;
    float total = 0.0f;
    for (int i = 0; i < m->count; ++i) total += item_height(b, &m->items[i]);
    float y = r.y + roundf((r.h - total) * 0.5f);
    const float inset = gr_px(ui, 5.0f), left = gr_px(ui, 30.0f), right = gr_px(ui, 16.0f);
    for (int i = 0; i < m->count; ++i) {
        const GrMenuItem* it = &m->items[i];
        const float ih = item_height(b, it);
        if (!it->label) {
            gr_canvas_rect(c, (GrRectF){ r.x + inset * 2.0f, roundf(y + ih * 0.5f), r.w - inset * 4.0f, fmaxf(1.0f, gr_px(ui, 1.0f)) },
                           GR_C_POPUP_LINE, 0.0f);
            y += ih;
            continue;
        }
        bool checked;
        const bool on = enabled(it, st, ctx, &checked);
        if (i == b->hot && on)
            gr_canvas_rect(c, (GrRectF){ r.x + inset, y, r.w - inset * 2.0f, ih }, GR_C_ACCENT_SOFT, gr_px(ui, 5.0f));
        const GrColor tc = on ? GR_C_TEXT : GR_C_TEXT_FAINT;
        if (checked) {
            const int px = (int)gr_px(ui, 10.0f);
            GrAtlasSlot s;
            if (gr_icon(ui->icons, GR_ICON_CHECK, px, &s))
                gr_canvas_mask(c, (int)(r.x + roundf((left - (float)px) * 0.5f) + inset * 0.5f), (int)roundf(y + (ih - (float)px) * 0.5f), s, GR_C_ACCENT_HI);
        }
        const float base = roundf(y + ih * 0.5f + gr_font_cap(f) * 0.5f);
        gr_text(c, f, r.x + left, base, it->label, tc, 0.0f);
        if (it->shortcut) {
            const float kw = gr_font_width(f, it->shortcut, -1);
            gr_text(c, f, roundf(r.x + r.w - right - kw), base, it->shortcut, on ? GR_C_TEXT_FAINT : GR_C_TEXT_FAINT, 0.0f);
        }
        y += ih;
    }
}

int gr_menu_find(const GrMenuBar* b, wchar_t mnemonic) {
    if (mnemonic >= L'A' && mnemonic <= L'Z') mnemonic = (wchar_t)(mnemonic - L'A' + L'a');
    for (int i = 0; i < b->count; ++i) if (b->menus[i].mnemonic == mnemonic) return i;
    return -1;
}

int gr_menu_key(GrMenuBar* b, const GrUi* ui, UINT vk, GrMenuStateFn st, void* ctx) {
    if (b->open < 0) return 0;
    const GrMenu* m = &b->menus[b->open];
    bool chk;
    switch (vk) {
        case VK_ESCAPE:
            gr_menu_close(b);
            return 0;
        case VK_LEFT:
        case VK_RIGHT: {
            int next = (b->open + (vk == VK_RIGHT ? 1 : b->count - 1)) % b->count;
            gr_menu_open(b, ui, next, true, st, ctx);
            return 0;
        }
        case VK_UP:
        case VK_DOWN: {
            const int step = vk == VK_DOWN ? 1 : -1;
            int i = b->hot;
            for (int n = 0; n < m->count; ++n) {
                i = i < 0 ? (step > 0 ? 0 : m->count - 1) : (i + step + m->count) % m->count;
                if (enabled(&m->items[i], st, ctx, &chk)) { b->hot = i; break; }
            }
            b->keyboard = true;
            return 0;
        }
        case VK_RETURN:
        case VK_SPACE:
            if (b->hot >= 0 && enabled(&m->items[b->hot], st, ctx, &chk)) {
                int cmd = m->items[b->hot].cmd;
                gr_menu_close(b);
                return cmd;
            }
            return 0;
        default:
            return 0;
    }
}
