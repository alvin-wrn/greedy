#include "ui/gr_panel.h"
#include "base/gr_fault.h"
#include "ui/gr_tooltip.h"
#include <wchar.h>

/* Every call into a panel runs inside its component's guard: a panel that crashes is stopped and
   shows that it stopped; the window and the other panels go on */
typedef enum { C_DRAW, C_PRESS, C_DRAG, C_RELEASE, C_WHEEL, C_KEY, C_CHAR, C_VISIBLE, C_HOVER, C_MOVE, C_DROP, C_CONTEXT } CallKind;
typedef struct Call {
    GrPanel* p; CallKind kind; uint32_t id, id2; float x, y; int clicks; bool shift, ctrl, flag; UINT vk; wchar_t c;
    GrUi* ui; GrRectF body; bool result; const struct GrDragItem* item;
} Call;

static void run_call(void* arg) {
    Call* c = (Call*)arg;
    GrPanel* p = c->p;
    switch (c->kind) {
        case C_DRAW:    p->typing = false; p->draw(p, c->ui, c->body); break;
        case C_PRESS:   p->press(p, c->id, c->x, c->y, c->clicks, c->shift, c->ctrl); break;
        case C_DRAG:    p->drag(p, c->id, c->x, c->y); break;
        case C_RELEASE: p->release(p, c->id, c->x, c->y, c->flag); break;
        case C_WHEEL:   c->result = p->wheel(p, c->x, c->y, c->body.h); break;
        case C_KEY:     c->result = p->key(p, c->vk, c->ctrl, c->shift); break;
        case C_CHAR:    c->result = p->chr(p, c->c); break;
        case C_VISIBLE: p->visible(p, c->flag); break;
        case C_HOVER:   p->hover(p, c->id, c->id2); break;
        case C_MOVE:    p->move(p, c->x, c->y, c->flag); break;
        case C_CONTEXT: p->context(p, c->id, c->x, c->y); break;
        case C_DROP:    c->result = p->drop(p, c->item, c->clicks, c->x, c->y); break;
    }
}

static bool call(Call* c) {
    if (!gr_comp_ok(c->p->comp)) return false;
    if (!gr_guard(c->p->comp, run_call, c)) { gr_panel_damage_all(c->p); return false; }
    return true;
}

void gr_hit_add(GrPanel* p, uint32_t id, GrRectF r, GrCursor cursor) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    /* Only what is inside the body can be reached */
    const GrRectF b = p->body;
    const float x0 = fmaxf(r.x, b.x), y0 = fmaxf(r.y, b.y);
    const float x1 = fminf(r.x + r.w, b.x + b.w), y1 = fminf(r.y + r.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return;
    GrHit h = { id, { x0, y0, x1 - x0, y1 - y0 }, (uint8_t)cursor, -1 };
    gr_vec_push(&p->hits, h);
}

uint32_t gr_hit_at(const GrPanel* p, float x, float y, GrCursor* cursor) {
    for (size_t i = p->hits.count; i-- > 0;)
        if (gr_rectf_has(p->hits.items[i].r, x, y)) {
            if (cursor) *cursor = (GrCursor)p->hits.items[i].cursor;
            return p->hits.items[i].id;
        }
    if (cursor) *cursor = GR_CURSOR_ARROW;
    return GR_HIT_NONE;
}

GrRectF gr_hit_rect(const GrPanel* p, uint32_t id) {
    for (size_t i = p->hits.count; i-- > 0;)
        if (p->hits.items[i].id == id) return p->hits.items[i].r;
    return (GrRectF){ 0, 0, 0, 0 };
}

static void tip_on(GrPanel* p, GrHit* h, const wchar_t* text) {
    if (!text || !text[0]) return;
    const size_t n = wcslen(text) + 1, at = p->tips.count;
    for (size_t i = 0; i < n; ++i) gr_vec_push(&p->tips, text[i]);
    if (p->tips.count == at + n) h->tip = (int32_t)at;
}

void gr_hit_tip(GrPanel* p, const wchar_t* text) {
    if (p->hits.count) tip_on(p, &p->hits.items[p->hits.count - 1], text);
}

void gr_hit_tip_id(GrPanel* p, uint32_t id, const wchar_t* text) {
    for (size_t i = p->hits.count; i-- > 0;)
        if (p->hits.items[i].id == id) { tip_on(p, &p->hits.items[i], text); return; }
}

const wchar_t* gr_hit_tip_of(const GrPanel* p, uint32_t id) {
    for (size_t i = p->hits.count; i-- > 0;)
        if (p->hits.items[i].id == id) return p->hits.items[i].tip >= 0 ? p->tips.items + p->hits.items[i].tip : NULL;
    return NULL;
}

void gr_panel_damage(GrPanel* p, GrRectF r) {
    if (p->damage && p->shown && r.w > 0.0f && r.h > 0.0f) p->damage(p->host, p, r);
}

void gr_panel_damage_all(GrPanel* p) {
    if (p->damage && p->shown) p->damage(p->host, p, (GrRectF){ 0, 0, 0, 0 });
}

void gr_panel_damage_hit(GrPanel* p, uint32_t id) {
    if (id != GR_HIT_NONE) gr_panel_damage(p, gr_hit_rect(p, id));
}

void gr_panel_draw(GrPanel* p, GrUi* ui, GrRectF body) {
    gr_vec_clear(&p->hits);
    gr_vec_clear(&p->tips);
    p->body = body;
    p->ui = *ui;
    if (!gr_comp_ok(p->comp)) {
        /* Stopped by a fault: say so where it was */
        GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
        if (f) {
            const float x = body.x + gr_px(ui, GR_PAD), y = body.y + gr_px(ui, 28.0f);
            gr_text(ui->canvas, f, x, y, L"This panel stopped after a fault.", GR_C_WARN, body.w - gr_px(ui, GR_PAD) * 2.0f);
            gr_text(ui->canvas, f, x, y + gr_px(ui, 18.0f), L"Close it and open it again to restart it. Details: Help > Open Incident Log.", GR_C_TEXT_DIM, body.w - gr_px(ui, GR_PAD) * 2.0f);
        }
        return;
    }
    if (p->draw) { Call c = { .p = p, .kind = C_DRAW, .ui = ui, .body = body }; call(&c); }
}

static GrPanel* g_last;
GrPanel* gr_panel_last(void) { return g_last && g_last->shown ? g_last : NULL; }

static void set_hot(GrPanel* p, uint32_t id) {
    if (id == p->hot) return;
    const uint32_t before = p->hot;
    p->hot = id;
    if (p->hover) { Call c = { .p = p, .kind = C_HOVER, .id = before, .id2 = id }; call(&c); }
    else { gr_panel_damage_hit(p, before); gr_panel_damage_hit(p, id); }
}

void gr_panel_mouse_move(GrPanel* p, float x, float y) {
    if (p->move) { Call c = { .p = p, .kind = C_MOVE, .x = x, .y = y, .flag = true }; call(&c); }
    if (p->active != GR_HIT_NONE) {
        if (p->drag) { Call c = { .p = p, .kind = C_DRAG, .id = p->active, .x = x, .y = y }; call(&c); }
        set_hot(p, gr_hit_at(p, x, y, NULL) == p->active ? p->active : GR_HIT_NONE);
        gr_tooltip_hide();
        return;
    }
    set_hot(p, gr_hit_at(p, x, y, NULL));
    gr_tooltip_track(p, p->hot, x, y);
}

void gr_panel_mouse_down(GrPanel* p, float x, float y, int clicks, bool shift, bool ctrl) {
    const uint32_t id = gr_hit_at(p, x, y, NULL);
    gr_tooltip_hide();
    p->focused = true;
    g_last = p;
    p->clicks = clicks;
    p->active = id;
    set_hot(p, id);
    gr_panel_damage_hit(p, id);
    if (p->press) { Call c = { .p = p, .kind = C_PRESS, .id = id, .x = x, .y = y, .clicks = clicks, .shift = shift, .ctrl = ctrl }; call(&c); }
}

void gr_panel_mouse_up(GrPanel* p, float x, float y) {
    const uint32_t id = p->active;
    if (id == GR_HIT_NONE) return;
    p->active = GR_HIT_NONE;
    const bool inside = gr_hit_at(p, x, y, NULL) == id;
    gr_panel_damage_hit(p, id);
    if (p->release) { Call c = { .p = p, .kind = C_RELEASE, .id = id, .x = x, .y = y, .flag = inside }; call(&c); }
    set_hot(p, gr_hit_at(p, x, y, NULL));
}

void gr_panel_mouse_leave(GrPanel* p) {
    if (p->move) { Call c = { .p = p, .kind = C_MOVE, .flag = false }; call(&c); }
    if (p->active == GR_HIT_NONE) set_hot(p, GR_HIT_NONE);
    gr_tooltip_forget(p);
}

bool gr_panel_wheel(GrPanel* p, float x, float y, float dy) {
    Call c = { .p = p, .kind = C_WHEEL, .x = x, .y = y, .body = { 0, 0, 0, dy } };
    return p->wheel && call(&c) && c.result;
}

bool gr_panel_key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    Call c = { .p = p, .kind = C_KEY, .vk = vk, .ctrl = ctrl, .shift = shift };
    return p->key && call(&c) && c.result;
}

bool gr_panel_char(GrPanel* p, wchar_t ch) {
    Call c = { .p = p, .kind = C_CHAR, .c = ch };
    return p->chr && call(&c) && c.result;
}

/* What a right click is over. An open menu covers the panel (ui/gr_popup): it closes, and what it covered gets
   the click, as in any program. */
static uint32_t under_menu(const GrPanel* p, float x, float y) {
    for (size_t i = p->hits.count; i-- > 0;) {
        if (gr_id_index(p->hits.items[i].id) != GR_POPUP_COVER) continue;
        const uint32_t kind = gr_id_kind(p->hits.items[i].id);
        for (size_t k = p->hits.count; k-- > 0;)
            if (gr_id_kind(p->hits.items[k].id) != kind && gr_rectf_has(p->hits.items[k].r, x, y)) return p->hits.items[k].id;
        return GR_HIT_NONE;
    }
    return gr_hit_at(p, x, y, NULL);
}

void gr_panel_context(GrPanel* p, float x, float y) {
    if (!p->context || p->active != GR_HIT_NONE) return;
    gr_tooltip_hide();
    p->focused = true;          /* what it chooses may need the keyboard (a name to write) */
    g_last = p;
    Call c = { .p = p, .kind = C_CONTEXT, .id = under_menu(p, x, y), .x = x, .y = y };
    call(&c);
}

bool gr_panel_drop(GrPanel* p, const struct GrDragItem* item, int phase, float x, float y) {
    Call c = { .p = p, .kind = C_DROP, .item = item, .clicks = phase, .x = x, .y = y };
    return p->drop && call(&c) && c.result;
}

GrCursor gr_panel_cursor(const GrPanel* p, float x, float y) {
    if (p->active != GR_HIT_NONE)
        for (size_t i = 0; i < p->hits.count; ++i) if (p->hits.items[i].id == p->active) return (GrCursor)p->hits.items[i].cursor;
    GrCursor c = GR_CURSOR_ARROW;
    gr_hit_at(p, x, y, &c);
    return c;
}

void gr_panel_set_visible(GrPanel* p, bool on) {
    if (p->shown == on) return;
    p->shown = on;
    if (!on) { p->hot = p->active = GR_HIT_NONE; p->focused = false; }
    if (p->visible) { Call c = { .p = p, .kind = C_VISIBLE, .flag = on }; if (!on || gr_comp_ok(p->comp)) { if (gr_comp_ok(p->comp)) call(&c); else run_call(&c); } }
}

void gr_panel_free(GrPanel* p) { if (g_last == p) g_last = NULL; gr_tooltip_forget(p); gr_vec_free(&p->hits); gr_vec_free(&p->tips); }
