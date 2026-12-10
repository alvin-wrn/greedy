#include "ui/gr_tooltip.h"
#include "ui/gr_theme.h"
#include <string.h>
#include <wchar.h>

#define DELAY_MS  550       /* resting this long shows it; Windows' own is about 500 */
#define NEXT_MS   80        /* moving from one control to the next while one shows: almost at once */
#define MAX_W     320.0f    /* DIPs: past this it wraps */

static struct {
    GrPanel* p;             /* the panel the control is in */
    uint32_t id;
    float x, y;             /* the mouse when it was armed */
    bool shown, armed;
    UINT_PTR timer;
    wchar_t text[512];
    GrRectF r;              /* where it was drawn, to take it away */

} T;

static void damage_card(void) {
    if (T.p && T.r.w > 0.0f && T.p->damage && T.p->shown) T.p->damage(T.p->host, T.p, T.r);
}

static bool measure(const GrUi* ui, float* cw, float* ch);

static void CALLBACK fire(HWND h, UINT msg, UINT_PTR id, DWORD t) {
    (void)h; (void)msg; (void)t;
    KillTimer(NULL, id);
    if (id != T.timer) return;
    T.timer = 0;
    if (!T.armed || !T.p) return;
    const wchar_t* s = gr_hit_tip_of(T.p, T.id);
    if (!s) return;
    wcsncpy(T.text, s, 511);
    T.text[511] = 0;
    T.shown = true;
    /* Where it lands depends on the window's edges, known when drawn: everywhere it could land is asked for */
    T.r = (GrRectF){ 0, 0, 0, 0 };
    float cw, ch;
    const GrRectF hit = gr_hit_rect(T.p, T.id);
    if (measure(&T.p->ui, &cw, &ch) && T.p->damage && T.p->shown)
        T.p->damage(T.p->host, T.p, (GrRectF){ T.x - cw - 4.0f, hit.y - ch - 12.0f, cw * 2.0f + 8.0f, hit.h + ch * 2.0f + 24.0f });
}

static void arm(UINT ms) {
    if (T.timer) KillTimer(NULL, T.timer);
    T.timer = SetTimer(NULL, 0, ms, fire);
}

void gr_tooltip_hide(void) {
    if (T.timer) { KillTimer(NULL, T.timer); T.timer = 0; }
    if (T.shown) damage_card();
    T.shown = false;
    T.armed = false;
}

void gr_tooltip_track(GrPanel* p, uint32_t hot, float x, float y) {
    if (p == T.p && hot == T.id && (T.shown || T.armed)) return;   /* still on it: it stays where it is */
    const bool was = T.shown;
    gr_tooltip_hide();
    T.p = p;
    T.id = hot;
    T.x = x;
    T.y = y;
    if (hot == GR_HIT_NONE || !gr_hit_tip_of(p, hot)) return;
    T.armed = true;
    arm(was ? NEXT_MS : DELAY_MS);
}

void gr_tooltip_forget(GrPanel* p) {
    if (T.p != p) return;
    gr_tooltip_hide();
    T.p = NULL;
    T.id = GR_HIT_NONE;
}

/* Lines broken at spaces to fit max_w; returns how many, starts and lengths out */
static int wrap(GrFont* f, const wchar_t* s, float max_w, int* at, int* len, int cap) {
    int n = 0;
    const int total = (int)wcslen(s);
    int i = 0;
    while (i < total && n < cap) {
        int end = i, last_space = -1;
        while (end < total && s[end] != L'\n') {
            if (s[end] == L' ') last_space = end;
            if (gr_font_width(f, s + i, end - i + 1) > max_w) break;
            end++;
        }
        if (end < total && s[end] != L'\n' && last_space > i) end = last_space;
        at[n] = i;
        len[n] = end - i;
        n++;
        i = end;
        if (i < total && (s[i] == L' ' || s[i] == L'\n')) i++;
    }
    return n;
}

typedef struct Lay { GrFont *f, *fb; int n, title_len, at[16], len[16]; float pad, lh, maxw, cw, ch; bool titled; } Lay;

static bool lay_out(const GrUi* ui, Lay* L) {
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, 12.0f * ui->scale);
    GrFont* fb = gr_font_get(ui->fonts, GR_FONT_UI, 600, 12.0f * ui->scale);
    if (!f || !fb) return false;
    L->f = f; L->fb = fb;
    const wchar_t* nl = wcschr(T.text, L'\n');
    L->titled = nl != NULL;
    L->pad = gr_px(ui, 8.0f);
    L->lh = roundf(gr_font_ascent(f) + gr_font_descent(f) + gr_px(ui, 3.0f));
    L->maxw = gr_px(ui, MAX_W);
    float tw = 0.0f;
    L->title_len = 0;
    if (L->titled) {
        L->title_len = (int)(nl - T.text);
        tw = fminf(gr_font_width(fb, T.text, L->title_len), L->maxw);
        L->n = wrap(f, nl + 1, L->maxw, L->at, L->len, 16);
        for (int i = 0; i < L->n; ++i) { L->at[i] += L->title_len + 1; tw = fmaxf(tw, gr_font_width(f, T.text + L->at[i], L->len[i])); }
    } else {
        L->n = wrap(f, T.text, L->maxw, L->at, L->len, 16);
        for (int i = 0; i < L->n; ++i) tw = fmaxf(tw, gr_font_width(f, T.text + L->at[i], L->len[i]));
    }
    const float lines = (float)L->n + (L->titled ? 1.0f : 0.0f);
    L->cw = roundf(tw + L->pad * 2.0f);
    L->ch = roundf(lines * L->lh + L->pad * 2.0f - gr_px(ui, 3.0f));
    return true;
}

static bool measure(const GrUi* ui, float* cw, float* ch) {
    Lay L;
    if (!ui->fonts || !lay_out(ui, &L)) return false;
    *cw = L.cw; *ch = L.ch;
    return true;
}

void gr_tooltip_draw(GrUi* ui, float w, float h) {
    if (!T.shown || !T.p || T.p->ui.window != ui->window) return;
    GrRectF hit = gr_hit_rect(T.p, T.id);
    if (hit.w <= 0.0f) { T.shown = false; return; }
    Lay L;
    if (!lay_out(ui, &L)) return;
    GrFont* f = L.f; GrFont* fb = L.fb;
    const bool titled = L.titled;
    const int n = L.n, title_len = L.title_len;
    const int* at = L.at; const int* len = L.len;
    const float pad = L.pad, lh = L.lh, maxw = L.maxw, cw = L.cw, ch = L.ch;    /* Below the control, centred on the pointer; above it when there is no room below; kept in the window */
    float x = roundf(T.x - cw * 0.25f), y = roundf(hit.y + hit.h + gr_px(ui, 6.0f));
    if (y + ch > h - 2.0f) y = roundf(hit.y - ch - gr_px(ui, 6.0f));
    x = fmaxf(2.0f, fminf(x, w - cw - 2.0f));
    y = fmaxf(2.0f, y);
    const GrRectF r = { x, y, cw, ch };
    if (T.r.w > 0.0f && (T.r.x != r.x || T.r.y != r.y || T.r.w != r.w || T.r.h != r.h)) damage_card();
    T.r = (GrRectF){ r.x - 2.0f, r.y - 2.0f, r.w + 4.0f, r.h + 4.0f };
    const GrRectI outer = gr_canvas_clip_push(ui->canvas, (GrRectI){ 0, 0, (int)w, (int)h });
    gr_canvas_frame(ui->canvas, r, GR_RGB(0x24242B), gr_px(ui, 5.0f), 1.0f, GR_RGBA(0xFFFFFF, 0x26));
    float ty = r.y + pad + gr_font_ascent(f);
    if (titled) {
        wchar_t tbuf[160];
        const int k = title_len < 159 ? title_len : 159;
        wmemcpy(tbuf, T.text, (size_t)k);
        tbuf[k] = 0;
        gr_text(ui->canvas, fb, r.x + pad, roundf(ty), tbuf, GR_C_TEXT, maxw);
        ty += lh;
    }
    for (int i = 0; i < n; ++i) {
        wchar_t line[400];
        const int k = len[i] < 399 ? len[i] : 399;
        wmemcpy(line, T.text + at[i], (size_t)k);
        line[k] = 0;
        gr_text(ui->canvas, f, r.x + pad, roundf(ty), line, titled ? GR_C_TEXT_DIM : GR_C_TEXT, maxw);
        ty += lh;
    }
    gr_canvas_clip(ui->canvas, outer);
}
