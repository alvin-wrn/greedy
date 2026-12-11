#include "ui/gr_controls.h"
#include <string.h>
#include <wchar.h>

static GrFont* label_font(GrUi* ui) { return gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale); }

static float baseline(GrFont* f, GrRectF r) { return roundf(r.y + r.h * 0.5f + gr_font_cap(f) * 0.5f); }

void gr_draw_icon(GrUi* ui, GrIconId icon, GrRectF r, float dip, GrColor color) {
    const int px = (int)gr_px(ui, dip);
    GrAtlasSlot s;
    if (px > 0 && gr_icon(ui->icons, icon, px, &s))
        gr_canvas_mask(ui->canvas, (int)(r.x + roundf((r.w - (float)px) * 0.5f)), (int)(r.y + roundf((r.h - (float)px) * 0.5f)), s, color);
}

static GrColor plate(const GrPanel* p, uint32_t id) {
    if (p->active == id && p->hot == id) return GR_C_PRESS;
    if (p->hot == id && (p->active == GR_HIT_NONE || p->active == id)) return GR_C_HOVER;
    return 0;
}

/* ---- Buttons ---- */

float gr_button_width(GrUi* ui, const wchar_t* label, GrIconId icon) {
    GrFont* f = label_font(ui);
    float w = gr_px(ui, 20.0f) + (f && label ? gr_font_width(f, label, -1) : 0.0f);
    if (icon != GR_ICON_COUNT) w += gr_px(ui, label ? 18.0f : 4.0f);
    return roundf(w);
}

void gr_button(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* label, GrIconId icon, bool primary, bool enabled) {
    if (enabled) gr_hit_add(p, id, r, GR_CURSOR_HAND);
    if (!gr_canvas_visible(ui->canvas, r)) return;
    const float rad = gr_px(ui, 4.0f);
    /* The main action is told by its tint, not shouted: a faint wash of the accent, an accent edge and
       accent text, as calm as the rest of the interface */
    const GrColor fill = primary ? GR_RGBA(0x8A69F8, enabled ? 0x24 : 0x10) : GR_C_FIELD;
    const GrColor edge = primary ? GR_RGBA(0x8A69F8, enabled ? 0x80 : 0x38) : GR_C_FIELD_LINE;
    gr_canvas_frame(ui->canvas, r, fill, rad, fmaxf(1.0f, gr_px(ui, 1.0f)), edge);
    const GrColor pl = enabled ? plate(p, id) : 0;
    if (pl) gr_canvas_rect(ui->canvas, r, pl, rad);
    const GrColor fg = !enabled ? GR_C_TEXT_FAINT : primary ? GR_C_ACCENT_HI : GR_C_TEXT;
    GrFont* f = label_font(ui);
    float x = r.x + gr_px(ui, 10.0f);
    if (icon != GR_ICON_COUNT) {
        const float iw = gr_px(ui, 14.0f);
        if (!label) x = r.x + roundf((r.w - iw) * 0.5f);
        gr_draw_icon(ui, icon, (GrRectF){ x, r.y, iw, r.h }, 12.0f, fg);
        x += iw + gr_px(ui, 4.0f);
    }
    if (f && label) {
        const float tw = gr_font_width(f, label, -1);
        if (icon == GR_ICON_COUNT) x = roundf(r.x + (r.w - tw) * 0.5f);
        gr_text(ui->canvas, f, x, baseline(f, r), label, fg, r.x + r.w - x - gr_px(ui, 6.0f));
    }
}

void gr_icon_button(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, GrIconId icon, bool on) {
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
    if (!gr_canvas_visible(ui->canvas, r)) return;
    const GrColor pl = plate(p, id);
    if (on) gr_canvas_rect(ui->canvas, r, GR_C_ACCENT_SOFT, gr_px(ui, 4.0f));
    if (pl) gr_canvas_rect(ui->canvas, r, pl, gr_px(ui, 4.0f));
    gr_draw_icon(ui, icon, r, 14.0f, on ? GR_C_ACCENT_HI : p->hot == id ? GR_C_TEXT : GR_C_TEXT_DIM);
}

/* ---- Tabs and segmented controls ---- */

void gr_tabs(GrUi* ui, GrPanel* p, uint32_t kind, GrRectF r, const wchar_t* const* labels, int n, int selected) {
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    float x = r.x;
    for (int i = 0; i < n; ++i) {
        const float w = roundf((f ? gr_font_width(f, labels[i], -1) : 40.0f) + gr_px(ui, 20.0f));
        const GrRectF t = { x, r.y, w, r.h };
        const uint32_t id = gr_id(kind, (uint32_t)i);
        gr_hit_add(p, id, t, GR_CURSOR_HAND);
        if (gr_canvas_visible(ui->canvas, t)) {
            const GrColor pl = i == selected ? 0 : plate(p, id);
            if (pl) gr_canvas_rect(ui->canvas, (GrRectF){ t.x, t.y + gr_px(ui, 3.0f), t.w, t.h - gr_px(ui, 6.0f) }, pl, gr_px(ui, 4.0f));
            if (f) gr_text(ui->canvas, f, t.x + gr_px(ui, 10.0f), baseline(f, t), labels[i],
                           i == selected ? GR_C_TEXT : p->hot == id ? GR_C_TEXT : GR_C_TEXT_DIM, 0.0f);
            if (i == selected)
                gr_canvas_rect(ui->canvas, (GrRectF){ t.x + gr_px(ui, 8.0f), t.y + t.h - line * 2.0f, t.w - gr_px(ui, 16.0f), line * 2.0f }, GR_C_ACCENT, line);
        }
        x += w;
    }
    if (gr_canvas_visible(ui->canvas, (GrRectF){ r.x, r.y + r.h - line, r.w, line }))
        gr_canvas_rect(ui->canvas, (GrRectF){ r.x, r.y + r.h - line, r.w, line }, GR_C_LINE, 0.0f);
}

void gr_segmented(GrUi* ui, GrPanel* p, uint32_t kind, GrRectF r, const wchar_t* const* labels, int n, int selected, bool enabled) {
    if (n <= 0) return;
    const float rad = gr_px(ui, 4.0f), inset = gr_px(ui, 2.0f);
    const float w = r.w / (float)n;
    for (int i = 0; i < n && enabled; ++i)
        gr_hit_add(p, gr_id(kind, (uint32_t)i), (GrRectF){ roundf(r.x + w * (float)i), r.y, roundf(w), r.h }, GR_CURSOR_HAND);
    if (!gr_canvas_visible(ui->canvas, r)) return;
    gr_canvas_frame(ui->canvas, r, GR_C_FIELD, rad, fmaxf(1.0f, gr_px(ui, 1.0f)), GR_C_FIELD_LINE);
    GrFont* f = label_font(ui);
    for (int i = 0; i < n; ++i) {
        const float x0 = roundf(r.x + w * (float)i), x1 = roundf(r.x + w * (float)(i + 1));
        const GrRectF seg = { x0 + inset, r.y + inset, x1 - x0 - inset * 2.0f, r.h - inset * 2.0f };
        const uint32_t id = gr_id(kind, (uint32_t)i);
        if (i == selected) gr_canvas_rect(ui->canvas, seg, enabled ? GR_C_ACCENT_SOFT : GR_C_HOVER, rad - 1.0f);
        else if (enabled) { const GrColor pl = plate(p, id); if (pl) gr_canvas_rect(ui->canvas, seg, pl, rad - 1.0f); }
        if (f) {
            const float tw = gr_font_width(f, labels[i], -1);
            const GrColor c = !enabled ? GR_C_TEXT_FAINT : i == selected ? GR_C_TEXT : GR_C_TEXT_DIM;
            gr_text(ui->canvas, f, roundf(seg.x + fmaxf(gr_px(ui, 4.0f), (seg.w - tw) * 0.5f)), baseline(f, seg), labels[i], c, seg.w - gr_px(ui, 6.0f));
        }
    }
}

void gr_switch_row(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* label, bool on, bool enabled) {
    if (enabled) gr_hit_add(p, id, r, GR_CURSOR_HAND);
    if (!gr_canvas_visible(ui->canvas, r)) return;
    GrFont* f = label_font(ui);
    const float sw = gr_px(ui, 28.0f), sh = gr_px(ui, 16.0f);
    const GrRectF s = { r.x + r.w - sw, roundf(r.y + (r.h - sh) * 0.5f), sw, sh };
    if (f) gr_text(ui->canvas, f, r.x, baseline(f, r), label, enabled ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT, s.x - r.x - gr_px(ui, 8.0f));
    const GrColor track = !enabled ? GR_C_TRACK : on ? GR_C_ACCENT : GR_C_FIELD_LINE;
    gr_canvas_rect(ui->canvas, s, track, sh * 0.5f);
    if (enabled && p->hot == id) gr_canvas_rect(ui->canvas, s, GR_C_HOVER, sh * 0.5f);
    const float k = sh - gr_px(ui, 4.0f);
    const float kx = on ? s.x + s.w - k - gr_px(ui, 2.0f) : s.x + gr_px(ui, 2.0f);
    gr_canvas_rect(ui->canvas, (GrRectF){ kx, s.y + gr_px(ui, 2.0f), k, k }, enabled ? GR_RGB(0xFFFFFF) : GR_C_TEXT_FAINT, k * 0.5f);
}

float gr_chip_width(GrUi* ui, const wchar_t* label, const wchar_t* count) {
    GrFont* f = label_font(ui);
    if (!f) return 40.0f;
    float w = gr_font_width(f, label, -1) + gr_px(ui, 16.0f);
    if (count && count[0]) w += gr_font_width(f, count, -1) + gr_px(ui, 6.0f);
    return roundf(w);
}

void gr_chip(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* label, const wchar_t* count, bool on) {
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
    if (!gr_canvas_visible(ui->canvas, r)) return;
    const float rad = r.h * 0.5f, line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_frame(ui->canvas, r, on ? GR_C_ACCENT_SOFT : GR_C_FIELD, rad, line, on ? GR_C_ACCENT : GR_C_FIELD_LINE);
    const GrColor pl = plate(p, id);
    if (pl) gr_canvas_rect(ui->canvas, r, pl, rad);
    GrFont* f = label_font(ui);
    if (!f) return;
    const float base = baseline(f, r);
    float x = r.x + gr_px(ui, 8.0f);
    x += gr_text(ui->canvas, f, x, base, label, on ? GR_C_TEXT : GR_C_TEXT_DIM, 0.0f);
    if (count && count[0]) gr_text(ui->canvas, f, x + gr_px(ui, 6.0f), base, count, on ? GR_C_ACCENT_HI : GR_C_TEXT_FAINT, 0.0f);
}

void gr_stepper(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* value, bool enabled) {
    const float bw = r.h;
    const GrRectF minus = { r.x, r.y, bw, r.h }, plus = { r.x + r.w - bw, r.y, bw, r.h };
    const GrRectF mid = { r.x + bw, r.y, r.w - bw * 2.0f, r.h };
    if (enabled) {
        gr_hit_add(p, id, mid, GR_CURSOR_SIZEWE);
        gr_hit_add(p, id + 1u, minus, GR_CURSOR_HAND);
        gr_hit_add(p, id + 2u, plus, GR_CURSOR_HAND);
    }
    if (!gr_canvas_visible(ui->canvas, r)) return;
    const float rad = gr_px(ui, 4.0f);
    gr_canvas_frame(ui->canvas, r, GR_C_FIELD, rad, fmaxf(1.0f, gr_px(ui, 1.0f)), GR_C_FIELD_LINE);
    for (int i = 0; i < 3 && enabled; ++i) {
        const uint32_t k = id + (uint32_t)i;
        const GrColor pl = plate(p, k);
        if (pl) gr_canvas_rect(ui->canvas, i == 0 ? mid : i == 1 ? minus : plus, pl, rad);
    }
    const GrColor fg = enabled ? GR_C_TEXT : GR_C_TEXT_FAINT;
    gr_draw_icon(ui, GR_ICON_MINUS, minus, 12.0f, enabled ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT);
    gr_draw_icon(ui, GR_ICON_PLUS, plus, 12.0f, enabled ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT);
    GrFont* f = label_font(ui);
    if (f) {
        const float tw = gr_font_width(f, value, -1);
        gr_text(ui->canvas, f, roundf(mid.x + (mid.w - tw) * 0.5f), baseline(f, mid), value, fg, mid.w);
    }
}

GrRectF gr_field_row(GrUi* ui, float x, float y, float w, float h, const wchar_t* label, float control_w) {
    GrFont* f = label_font(ui);
    const GrRectF row = { x, y, w, h };
    if (f && gr_canvas_visible(ui->canvas, row))
        gr_text(ui->canvas, f, x, baseline(f, row), label, GR_C_TEXT_DIM, w - control_w - gr_px(ui, 8.0f));
    return (GrRectF){ x + w - control_w, y, control_w, h };
}

/* ---- Scrolling ---- */

void gr_scroll_clamp(GrScroll* s) {
    const float max = fmaxf(0.0f, s->content - s->view);
    s->pos = GR_CLAMP(roundf(s->pos), 0.0f, max);
}

bool gr_scroll_by(GrScroll* s, float dy) {
    const float before = s->pos;
    s->pos += dy;
    gr_scroll_clamp(s);
    return s->pos != before;
}

GrRectF gr_scroll_track(const GrUi* ui, GrRectF view) {
    const float w = gr_px(ui, 10.0f);
    return (GrRectF){ view.x + view.w - w, view.y, w, view.h };
}

GrRectF gr_scroll_thumb(const GrScroll* s, const GrUi* ui, GrRectF view) {
    if (s->content <= s->view + 0.5f) return (GrRectF){ 0, 0, 0, 0 };
    const float m = gr_px(ui, 2.0f);
    const float track = view.h - m * 2.0f;
    const float th = fmaxf(gr_px(ui, 24.0f), track * s->view / s->content);
    const float ty = view.y + m + (track - th) * (s->pos / (s->content - s->view));
    const GrRectF t = gr_scroll_track(ui, view);
    return (GrRectF){ t.x, roundf(ty), t.w, roundf(th) };
}

void gr_scroll_draw(GrUi* ui, GrPanel* p, uint32_t id, const GrScroll* s, GrRectF view) {
    const GrRectF th = gr_scroll_thumb(s, ui, view);
    if (th.h <= 0.0f) return;
    gr_hit_add(p, id, gr_scroll_track(ui, view), GR_CURSOR_ARROW);
    if (!gr_canvas_visible(ui->canvas, th)) return;
    const bool lit = p->hot == id || p->active == id;
    const float w = lit ? gr_px(ui, 6.0f) : gr_px(ui, 4.0f), m = gr_px(ui, 3.0f);
    gr_canvas_rect(ui->canvas, (GrRectF){ th.x + th.w - w - m, th.y, w, th.h }, lit ? GR_RGBA(0xFFFFFF, 0x50) : GR_RGBA(0xFFFFFF, 0x24), w * 0.5f);
}

void gr_scroll_press(GrScroll* s, const GrUi* ui, GrRectF view, float y) {
    const GrRectF th = gr_scroll_thumb(s, ui, view);
    if (th.h <= 0.0f) return;
    if (y >= th.y && y < th.y + th.h) { s->grab = y - th.y; return; }
    /* On the track: the thumb jumps there, centred under the mouse, and follows from then on */
    s->grab = th.h * 0.5f;
    gr_scroll_drag(s, ui, view, y);
}

bool gr_scroll_drag(GrScroll* s, const GrUi* ui, GrRectF view, float y) {
    const GrRectF th = gr_scroll_thumb(s, ui, view);
    if (th.h <= 0.0f) return false;
    const float m = gr_px(ui, 2.0f);
    const float track = view.h - m * 2.0f - th.h;
    if (track <= 0.0f) return false;
    const float before = s->pos;
    s->pos = (y - s->grab - view.y - m) / track * (s->content - s->view);
    gr_scroll_clamp(s);
    return s->pos != before;
}

/* ---- Text field ---- */

void gr_textbox_set(GrTextBox* t, const wchar_t* s) {
    wcsncpy(t->text, s, GR_TEXT_MAX - 1);
    t->text[GR_TEXT_MAX - 1] = 0;
    t->len = (int)wcslen(t->text);
    t->caret = t->anchor = t->len;
    t->offset = 0.0f;
}

static void erase_selection(GrTextBox* t) {
    const int a = GR_MIN(t->caret, t->anchor), b = GR_MAX(t->caret, t->anchor);
    if (a == b) return;
    memmove(t->text + a, t->text + b, (size_t)(t->len - b + 1) * sizeof(wchar_t));
    t->len -= b - a;
    t->caret = t->anchor = a;
}

static bool insert(GrTextBox* t, const wchar_t* s, int n) {
    erase_selection(t);
    n = GR_MIN(n, GR_TEXT_MAX - 1 - t->len);
    if (n <= 0) return false;
    memmove(t->text + t->caret + n, t->text + t->caret, (size_t)(t->len - t->caret + 1) * sizeof(wchar_t));
    memcpy(t->text + t->caret, s, (size_t)n * sizeof(wchar_t));
    t->len += n;
    t->caret = t->anchor = t->caret + n;
    return true;
}

static bool is_word(wchar_t c) { return iswalnum(c) || c == L'_'; }

static int word_left(const GrTextBox* t, int i) {
    while (i > 0 && !is_word(t->text[i - 1])) i--;
    while (i > 0 && is_word(t->text[i - 1])) i--;
    return i;
}

static int word_right(const GrTextBox* t, int i) {
    while (i < t->len && !is_word(t->text[i])) i++;
    while (i < t->len && is_word(t->text[i])) i++;
    return i;
}

static void copy_selection(const GrTextBox* t) {
    const int a = GR_MIN(t->caret, t->anchor), b = GR_MAX(t->caret, t->anchor);
    if (a == b || !OpenClipboard(NULL)) return;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (size_t)(b - a + 1) * sizeof(wchar_t));
    if (g) {
        wchar_t* d = (wchar_t*)GlobalLock(g);
        memcpy(d, t->text + a, (size_t)(b - a) * sizeof(wchar_t));
        d[b - a] = 0;
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

bool gr_textbox_key(GrTextBox* t, UINT vk, bool ctrl, bool shift, bool* moved) {
    *moved = false;
    int c = t->caret;
    switch (vk) {
        case VK_LEFT:  c = ctrl ? word_left(t, c) : (t->caret != t->anchor && !shift ? GR_MIN(t->caret, t->anchor) : GR_MAX(0, c - 1)); break;
        case VK_RIGHT: c = ctrl ? word_right(t, c) : (t->caret != t->anchor && !shift ? GR_MAX(t->caret, t->anchor) : GR_MIN(t->len, c + 1)); break;
        case VK_HOME:  c = 0; break;
        case VK_END:   c = t->len; break;
        case VK_BACK:
            if (t->caret == t->anchor) {
                if (!t->caret) return false;
                t->anchor = ctrl ? word_left(t, t->caret) : t->caret - 1;
            }
            erase_selection(t);
            return true;
        case VK_DELETE:
            if (t->caret == t->anchor) {
                if (t->caret >= t->len) return false;
                t->anchor = ctrl ? word_right(t, t->caret) : t->caret + 1;
            }
            erase_selection(t);
            return true;
        case 'A': if (!ctrl) return false; t->anchor = 0; t->caret = t->len; *moved = true; return false;
        case 'C': if (!ctrl) return false; copy_selection(t); return false;
        case 'X': if (!ctrl) return false; copy_selection(t); erase_selection(t); return true;
        case 'V': {
            if (!ctrl || !OpenClipboard(NULL)) return false;
            bool changed = false;
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            const wchar_t* s = h ? (const wchar_t*)GlobalLock(h) : NULL;
            if (s) {
                int n = 0;
                while (s[n] && s[n] != L'\r' && s[n] != L'\n' && n < GR_TEXT_MAX) n++;     /* one line */
                changed = insert(t, s, n);
                GlobalUnlock(h);
            }
            CloseClipboard();
            return changed;
        }
        default: return false;
    }
    t->caret = c;
    if (!shift) t->anchor = c;
    *moved = true;
    return false;
}

bool gr_textbox_char(GrTextBox* t, wchar_t c) {
    if (c < 32 || c == 127) return false;              /* control keys come through gr_textbox_key */
    return insert(t, &c, 1);
}

static float text_in(const GrTextBox* t, const GrUi* ui) { return gr_px(ui, t->plain ? 9.0f : 26.0f); }

static int index_at(GrTextBox* t, GrUi* ui, GrRectF r, float x) {
    GrFont* f = label_font(ui);
    if (!f) return t->len;
    const float x0 = r.x + text_in(t, ui) - t->offset;
    float prev = 0.0f;
    for (int i = 1; i <= t->len; ++i) {
        const float w = gr_font_width(f, t->text, i);
        if (x < x0 + (prev + w) * 0.5f) return i - 1;
        prev = w;
    }
    return t->len;
}

void gr_textbox_click(GrTextBox* t, GrUi* ui, GrRectF r, float x, bool shift, int clicks) {
    if (clicks >= 2) { t->anchor = 0; t->caret = t->len; return; }
    t->caret = index_at(t, ui, r, x);
    if (!shift) t->anchor = t->caret;
}

void gr_textbox_drag(GrTextBox* t, GrUi* ui, GrRectF r, float x) { t->caret = index_at(t, ui, r, x); }

void gr_textbox(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, GrTextBox* t, const wchar_t* placeholder, GrIconId icon, bool focused) {
    if (focused) p->typing = true;
    gr_hit_add(p, id, r, GR_CURSOR_IBEAM);
    if (!gr_canvas_visible(ui->canvas, r)) return;
    GrCanvas* c = ui->canvas;
    const float rad = gr_px(ui, 4.0f), line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_frame(c, r, GR_C_FIELD, rad, line, focused ? GR_C_ACCENT : p->hot == id ? GR_RGB(0x3D3D49) : GR_C_FIELD_LINE);
    if (icon != GR_ICON_COUNT) gr_draw_icon(ui, icon, (GrRectF){ r.x + gr_px(ui, 6.0f), r.y, gr_px(ui, 14.0f), r.h }, 12.0f, GR_C_TEXT_FAINT);
    GrFont* f = label_font(ui);
    if (!f) return;
    t->plain = icon == GR_ICON_COUNT;
    const float tx = r.x + text_in(t, ui), room = r.w - text_in(t, ui) - gr_px(ui, 8.0f);
    const float base = baseline(f, r);
    /* Keep the caret in view */
    const float cx = gr_font_width(f, t->text, t->caret);
    if (cx - t->offset > room) t->offset = cx - room;
    if (cx - t->offset < 0.0f) t->offset = cx;
    if (t->offset > 0.0f && gr_font_width(f, t->text, -1) - t->offset < room) t->offset = fmaxf(0.0f, gr_font_width(f, t->text, -1) - room);
    const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of((GrRectF){ tx - 1.0f, r.y, room + 2.0f, r.h }));
    if (!t->len) {
        if (placeholder) gr_text(c, f, tx, base, placeholder, GR_C_TEXT_FAINT, room);
    } else {
        if (focused && t->caret != t->anchor) {
            const float a = gr_font_width(f, t->text, GR_MIN(t->caret, t->anchor)), b = gr_font_width(f, t->text, GR_MAX(t->caret, t->anchor));
            gr_canvas_rect(c, (GrRectF){ tx + a - t->offset, r.y + gr_px(ui, 4.0f), b - a, r.h - gr_px(ui, 8.0f) }, GR_RGBA(0x8A69F8, 0x60), 0.0f);
        }
        gr_text(c, f, tx - t->offset, base, t->text, GR_C_TEXT, 0.0f);
    }
    if (focused)
        gr_canvas_rect(c, (GrRectF){ roundf(tx + cx - t->offset), r.y + gr_px(ui, 5.0f), line, r.h - gr_px(ui, 10.0f) }, GR_C_TEXT, 0.0f);
    gr_canvas_clip(c, outer);
}

/* ---- Logarithmic range ---- */

static float handle_x(GrRectF r, const GrUi* ui, float v) {
    const float pad = gr_px(ui, 7.0f);
    return r.x + pad + (r.w - pad * 2.0f) * v;
}

void gr_range(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const GrRange* v) {
    const float hs = gr_px(ui, 12.0f);
    const float lx = handle_x(r, ui, v->lo), hx = handle_x(r, ui, v->hi);
    const float cy = roundf(r.y + r.h * 0.5f);
    const GrRectF hl = { lx - hs * 0.5f, cy - hs * 0.5f, hs, hs }, hh = { hx - hs * 0.5f, cy - hs * 0.5f, hs, hs };
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
    gr_hit_add(p, id + 1u, (GrRectF){ hl.x - 3.0f, r.y, hl.w + 6.0f, r.h }, GR_CURSOR_SIZEWE);
    gr_hit_add(p, id + 2u, (GrRectF){ hh.x - 3.0f, r.y, hh.w + 6.0f, r.h }, GR_CURSOR_SIZEWE);
    if (!gr_canvas_visible(ui->canvas, r)) return;
    const float th = gr_px(ui, 4.0f);
    gr_canvas_rect(ui->canvas, (GrRectF){ handle_x(r, ui, 0.0f), cy - th * 0.5f, handle_x(r, ui, 1.0f) - handle_x(r, ui, 0.0f), th }, GR_C_TRACK, th * 0.5f);
    gr_canvas_rect(ui->canvas, (GrRectF){ lx, cy - th * 0.5f, hx - lx, th }, GR_C_ACCENT, th * 0.5f);
    for (int i = 0; i < 2; ++i) {
        const GrRectF h = i ? hh : hl;
        const uint32_t k = id + 1u + (uint32_t)i;
        const bool lit = p->hot == k || p->active == k;
        gr_canvas_frame(ui->canvas, h, GR_RGB(0xFFFFFF), hs * 0.5f, lit ? gr_px(ui, 3.0f) : gr_px(ui, 2.0f), GR_C_ACCENT);
    }
}

int gr_range_nearest(const GrRange* v, GrRectF r, const GrUi* ui, float x) {
    const float dl = fabsf(x - handle_x(r, ui, v->lo)), dh = fabsf(x - handle_x(r, ui, v->hi));
    if (dl == dh) return x < handle_x(r, ui, v->lo) ? 1 : 2;
    return dl < dh ? 1 : 2;
}

bool gr_range_drag(GrRange* v, GrRectF r, const GrUi* ui, int which, float x) {
    const float pad = gr_px(ui, 7.0f);
    float t = (x - r.x - pad) / fmaxf(1.0f, r.w - pad * 2.0f);
    t = GR_CLAMP(t, 0.0f, 1.0f);
    const GrRange before = *v;
    if (which == 1) v->lo = fminf(t, v->hi);
    else            v->hi = fmaxf(t, v->lo);
    return v->lo != before.lo || v->hi != before.hi;
}
