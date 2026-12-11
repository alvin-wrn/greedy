#include "ui/gr_popup.h"
#include "ui/gr_tooltip.h"
#include <string.h>
#include <wchar.h>

#define COVER GR_POPUP_COVER

void gr_popup_open(GrPopup* m, uint32_t kind, GrRectF anchor, int owner) {
    gr_vec_clear(&m->items);
    m->open = true;
    m->kind = kind;
    m->anchor = anchor;
    m->owner = owner;
    m->scroll = 0.0f;
    gr_tooltip_hide();
}

GrPopItem* gr_popup_add(GrPopup* m, const wchar_t* label, int cmd, bool enabled) {
    GrPopItem it;
    memset(&it, 0, sizeof it);
    wcsncpy(it.label, label, 63);
    it.cmd = cmd;
    it.icon = GR_ICON_COUNT;
    it.enabled = enabled;
    if (!gr_vec_push(&m->items, it)) return NULL;
    return &m->items.items[m->items.count - 1];
}

void gr_popup_heading(GrPopup* m, const wchar_t* label) { gr_popup_add(m, label, -1, false); }
void gr_popup_close(GrPopup* m) { m->open = false; }
void gr_popup_free(GrPopup* m) { gr_vec_free(&m->items); m->open = false; }

void gr_popup_draw(GrPopup* m, GrUi* ui, GrPanel* p, GrRectF body) {
    if (!m->open) return;
    GrCanvas* c = ui->canvas;
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_MENU_PX * ui->scale);
    GrFont* fh = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_SECTION_PX * ui->scale);
    if (!f || !fh) return;
    /* The cover first: anything outside the list closes it */
    gr_hit_add(p, gr_id(m->kind, COVER), body, GR_CURSOR_ARROW);
    const float ih = gr_px(ui, GR_MENU_ITEM_H), hh = gr_px(ui, 22.0f), pad = gr_px(ui, 6.0f), ip = gr_px(ui, 14.0f);
    float w = gr_px(ui, 180.0f), content = pad * 2.0f;
    bool icons = false;
    for (size_t i = 0; i < m->items.count; ++i) icons |= m->items.items[i].icon != GR_ICON_COUNT || m->items.items[i].checked;
    const float lx = gr_px(ui, 12.0f) + (icons ? ip + gr_px(ui, 8.0f) : 0.0f);
    for (size_t i = 0; i < m->items.count; ++i) {
        const GrPopItem* it = &m->items.items[i];
        const float dw = it->detail[0] ? gr_font_width(f, it->detail, -1) + gr_px(ui, 24.0f) : 0.0f;
        w = fmaxf(w, lx + gr_font_width(it->cmd < 0 ? fh : f, it->label, -1) + dw + gr_px(ui, 16.0f));
        content += it->cmd < 0 ? hh : ih;
    }
    w = fminf(roundf(w), body.w - gr_px(ui, 8.0f));
    /* Under the anchor, or above it if there's more room there; inside the body */
    const float below = body.y + body.h - (m->anchor.y + m->anchor.h) - gr_px(ui, 4.0f), above = m->anchor.y - body.y - gr_px(ui, 4.0f);
    const bool up = content > below && above > below;
    float h = fminf(content, fmaxf(ih * 2.0f, up ? above : below));
    float x = fminf(m->anchor.x, body.x + body.w - w - gr_px(ui, 4.0f));
    x = fmaxf(x, body.x + gr_px(ui, 4.0f));
    float y = up ? m->anchor.y - h - gr_px(ui, 2.0f) : m->anchor.y + m->anchor.h + gr_px(ui, 2.0f);
    /* At a point (a right click) there is nothing to leave in sight: slid up or down until all of it fits */
    if (m->anchor.w <= 1.0f && m->anchor.h <= 1.0f) {
        h = fminf(content, body.h - gr_px(ui, 8.0f));
        y = fmaxf(body.y + gr_px(ui, 4.0f), fminf(m->anchor.y + gr_px(ui, 2.0f), body.y + body.h - h - gr_px(ui, 4.0f)));
    }
    m->r = (GrRectF){ roundf(x), roundf(y), w, roundf(h) };
    m->content = content;
    m->view = m->r.h;
    m->scroll = GR_CLAMP(m->scroll, 0.0f, fmaxf(0.0f, content - m->view));
    /* A shadow, the card, then the items clipped to it */
    gr_canvas_rect(c, (GrRectF){ m->r.x + 2.0f, m->r.y + 3.0f, m->r.w, m->r.h }, GR_RGBA(0x000000, 0x50), gr_px(ui, 7.0f));
    gr_canvas_frame(c, m->r, GR_C_POPUP, gr_px(ui, 6.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_C_POPUP_LINE);
    const GrRectI o = gr_canvas_clip_push(c, gr_recti_of(m->r));
    float yy = m->r.y + pad - m->scroll;
    for (size_t i = 0; i < m->items.count; ++i) {
        const GrPopItem* it = &m->items.items[i];
        const bool head = it->cmd < 0;
        const float rh = head ? hh : ih;
        const GrRectF row = { m->r.x + gr_px(ui, 4.0f), yy, m->r.w - gr_px(ui, 8.0f), rh };
        yy += rh;
        if (row.y + row.h < m->r.y || row.y > m->r.y + m->r.h) continue;
        if (head) {
            gr_text(c, fh, row.x + gr_px(ui, 8.0f), roundf(row.y + row.h - gr_px(ui, 6.0f)), it->label, GR_C_TEXT_FAINT, row.w);
            continue;
        }
        const uint32_t id = gr_id(m->kind, (uint32_t)i);
        if (it->enabled && p->hot == id) gr_canvas_rect(c, row, GR_C_ACCENT_SOFT, gr_px(ui, 4.0f));
        const float base = roundf(row.y + (row.h + gr_font_cap(f)) * 0.5f);
        const GrColor tc = it->enabled ? GR_C_TEXT : GR_C_TEXT_FAINT;
        if (it->checked) gr_draw_icon(ui, GR_ICON_CHECK, (GrRectF){ row.x + gr_px(ui, 8.0f), row.y + (row.h - ip) * 0.5f, ip, ip }, 14.0f, GR_C_ACCENT);
        else if (it->icon != GR_ICON_COUNT) gr_draw_icon(ui, it->icon, (GrRectF){ row.x + gr_px(ui, 8.0f), row.y + (row.h - ip) * 0.5f, ip, ip }, 14.0f, it->enabled ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT);
        float dw = 0.0f;
        if (it->detail[0]) {
            dw = gr_font_width(f, it->detail, -1);
            gr_text(c, f, row.x + row.w - gr_px(ui, 8.0f) - dw, base, it->detail, GR_C_TEXT_FAINT, 0.0f);
            dw += gr_px(ui, 16.0f);
        }
        gr_text(c, f, row.x + lx - gr_px(ui, 4.0f), base, it->label, tc, row.w - lx - dw);
        const GrRectF hr = { row.x, fmaxf(row.y, m->r.y), row.w, fminf(row.y + row.h, m->r.y + m->r.h) - fmaxf(row.y, m->r.y) };
        gr_hit_add(p, id, hr, it->enabled ? GR_CURSOR_HAND : GR_CURSOR_ARROW);
        if (it->tip[0]) gr_hit_tip(p, it->tip);
    }
    gr_canvas_clip(c, o);
    /* Taller than the room: a thin bar says how much more there is */
    if (content > m->view + 0.5f) {
        const float th = fmaxf(gr_px(ui, 20.0f), m->view * m->view / content);
        const float ty = m->r.y + (m->view - th) * (m->scroll / (content - m->view));
        gr_canvas_rect(c, (GrRectF){ m->r.x + m->r.w - gr_px(ui, 5.0f), ty, gr_px(ui, 3.0f), th }, GR_RGBA(0xFFFFFF, 0x40), gr_px(ui, 1.5f));
    }
}

int gr_popup_press(GrPopup* m, uint32_t id, bool* mine) {
    *mine = false;
    if (!m->open) return -1;
    *mine = true;                                   /* while open, every press is the popup's */
    if (gr_id_kind(id) != m->kind) { m->open = false; return -1; }
    const uint32_t i = gr_id_index(id);
    if (i == COVER) { m->open = false; return -1; }
    if (i >= m->items.count || !m->items.items[i].enabled || m->items.items[i].cmd < 0) return -1;
    m->open = false;
    return m->items.items[i].cmd;
}

bool gr_popup_wheel(GrPopup* m, float x, float y, float dy) {
    if (!m->open) return false;
    if (gr_rectf_has(m->r, x, y)) m->scroll = GR_CLAMP(m->scroll + dy, 0.0f, fmaxf(0.0f, m->content - m->view));
    return true;
}

bool gr_popup_key(GrPopup* m, UINT vk) {
    if (!m->open) return false;
    if (vk == VK_ESCAPE) m->open = false;
    return true;
}

bool gr_bar_fit(GrBarGroup* g, int n, float x0, float x1, float y, float h, float gap, float more_w, GrRectF* more) {
    bool in[64];
    n = n > 64 ? 64 : n;
    for (int i = 0; i < n; ++i) in[i] = true;
    bool dropped = false;
    for (;;) {
        float need = 0.0f;
        int count = 0;
        for (int i = 0; i < n; ++i) if (in[i]) { need += g[i].w; count++; }
        need += gap * (float)(count > 0 ? count - 1 : 0);
        if (dropped) need += more_w + gap;
        if (need <= x1 - x0 || count == 0) break;
        /* The lowest priority still in; among equals the rightmost of the left-hand ones goes first */
        int worst = -1;
        for (int i = 0; i < n; ++i) if (in[i] && (worst < 0 || g[i].prio < g[worst].prio || (g[i].prio == g[worst].prio && !g[i].right))) worst = i;
        in[worst] = false;
        dropped = true;
    }
    /* Left groups from the left, right ones from the right end; the more button just left of the right ones */
    float l = x0, r = x1;
    for (int i = n - 1; i >= 0; --i) {
        g[i].r = (GrRectF){ 0, 0, 0, 0 };
        if (!in[i] || !g[i].right) continue;
        r -= g[i].w;
        g[i].r = (GrRectF){ r, y, g[i].w, h };
        r -= gap;
    }
    if (dropped && more) { r -= more_w; *more = (GrRectF){ r, y, more_w, h }; r -= gap; }
    int flex = -1;
    for (int i = 0; i < n; ++i) {
        if (!in[i] || g[i].right) continue;
        g[i].r = (GrRectF){ l, y, g[i].w, h };
        if (g[i].flex && flex < 0) flex = i;
        l += g[i].w + gap;
    }
    /* What is left goes to the first flexible group, the ones after it moved along */
    const float spare = r + gap - l;
    if (flex >= 0 && spare > 0.0f) {
        g[flex].r.w += spare;
        for (int i = flex + 1; i < n; ++i) if (in[i] && !g[i].right) g[i].r.x += spare;
    }
    return dropped;
}
