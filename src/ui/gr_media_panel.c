#include "media/gr_preview.h"
#include "media/gr_previewof.h"
#include "ui/gr_media_panel.h"
#include "ui/gr_dnd.h"
#include "base/gr_select.h"
#include "base/gr_events.h"
#include "base/gr_settings.h"
#include "media/gr_mtree.h"
#include "io/gr_devices.h"
#include "scene/gr_compose.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { HIT_SEARCH = 1, HIT_FILTERS, HIT_REFRESH, HIT_SCROLL, HIT_HIDDEN, HIT_MORE, HIT_CLEAR, HIT_ADD, HIT_RANGE = 16 };
enum { KIND_TYPE = 1, KIND_EXT, KIND_ROW, KIND_POP };
enum { CMD_PREVIEW, CMD_ADD, CMD_OPEN, CMD_SHOW, CMD_RELOAD, CMD_REMOVE, CMD_FOLDER };

#define EXT_SHOWN    12                      /* extension chips before "more" */
#define SIZE_DECADES 8.0                     /* the size scale: 1 KB .. 100 GB */

typedef struct ExtName { wchar_t s[16]; } ExtName;

typedef struct View {
    GrPanel        panel;
    GrMtree*       tree;
    bool           placed;                   /* roots added */
    int            sub_tree, sub_dev;
    /* What it filters by (kept in the settings) */
    GrTextBox      search;
    uint32_t       types;
    GR_VEC(ExtName) exts;                    /* by name: ids only exist once an extension is seen */
    GrRange        size;
    bool           hidden;
    bool           filters_open, all_exts;
    /* What it shows */
    uint8_t*       ext_on;
    int            ext_on_cap;
    bool           typing;
    int            range_which;
    uint32_t       sel;
    GrScroll       scroll;
    float          px, py;                   /* the press */
    GrPopup        pop;
    GrRectF        r_search, r_range, list;
    float          row_h;
} View;

static View* view_of(GrPanel* p) { return (View*)p->ctx; }

/* ---- Filter ------------------------------------------------------------------------------------- */

static uint64_t size_of(float v) { return (uint64_t)(1024.0 * pow(10.0, (double)v * SIZE_DECADES)); }

static void size_text(uint64_t b, wchar_t* out, int cap) {
    static const wchar_t* const u[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    double v = (double)b;
    int i = 0;
    while (v >= 1000.0 && i < 4) { v /= 1024.0; ++i; }
    swprintf(out, cap, v >= 100.0 || i == 0 ? L"%.0f %ls" : L"%.1f %ls", v, u[i]);
}

static bool ext_wanted(const View* v, const wchar_t* name) {
    for (size_t i = 0; i < v->exts.count; ++i) if (!wcscmp(v->exts.items[i].s, name)) return true;
    return false;
}

static void save(View* v) {
    gr_put_str("media.filter.text", v->search.text);
    gr_put_int("media.filter.types", (int)v->types);
    gr_put_num("media.filter.size_lo", v->size.lo);
    gr_put_num("media.filter.size_hi", v->size.hi);
    gr_put_bool("media.filter.hidden", v->hidden);
    gr_put_bool("media.filters_open", v->filters_open);
    wchar_t list[1024] = L"";
    size_t at = 0;
    for (size_t i = 0; i < v->exts.count; ++i) {
        const size_t n = wcslen(v->exts.items[i].s);
        if (at + n + 2 >= GR_COUNT(list)) break;
        if (at) list[at++] = L',';
        memcpy(list + at, v->exts.items[i].s, n * sizeof(wchar_t));
        at += n;
        list[at] = 0;
    }
    gr_put_str("media.filter.exts", list);
    gr_event_post(GR_EV_LAYOUT, 0, 0, NULL);      /* the workspace's settings get saved shortly */
}

static void apply(View* v) {
    GrMtFilter f;
    memset(&f, 0, sizeof f);
    f.types = v->types;
    f.size_min = v->size.lo > 0.0f ? size_of(v->size.lo) : 0;
    f.size_max = v->size.hi < 1.0f ? size_of(v->size.hi) : UINT64_MAX;
    f.text = v->search.text;
    f.hidden = v->hidden;
    if (v->exts.count) {
        const int n = gr_mt_ext_count(v->tree);
        if (n > v->ext_on_cap) {
            uint8_t* e = (uint8_t*)realloc(v->ext_on, (size_t)n);
            if (e) { v->ext_on = e; v->ext_on_cap = n; }
        }
        const int k = GR_MIN(n, v->ext_on_cap);
        for (int i = 0; i < k; ++i) v->ext_on[i] = i > 0 && ext_wanted(v, gr_mt_ext_name(v->tree, i));
        f.exts = v->ext_on;
        f.ext_count = k;
    }
    gr_mt_set_filter(v->tree, &f);
}

static void filter_changed(View* v) { apply(v); save(v); gr_panel_damage_all(&v->panel); }

static void toggle_ext(View* v, const wchar_t* name) {
    for (size_t i = 0; i < v->exts.count; ++i)
        if (!wcscmp(v->exts.items[i].s, name)) {
            memmove(v->exts.items + i, v->exts.items + i + 1, (v->exts.count - i - 1) * sizeof(ExtName));
            v->exts.count--;
            return;
        }
    ExtName e;
    memset(&e, 0, sizeof e);
    wcsncpy(e.s, name, GR_COUNT(e.s) - 1u);
    gr_vec_push(&v->exts, e);
}

static void load(View* v) {
    gr_textbox_set(&v->search, gr_set_str("media.filter.text", L""));
    v->types = (uint32_t)gr_set_int("media.filter.types", 0);
    v->size.lo = (float)GR_CLAMP(gr_set_num("media.filter.size_lo", 0.0), 0.0, 1.0);
    v->size.hi = (float)GR_CLAMP(gr_set_num("media.filter.size_hi", 1.0), 0.0, 1.0);
    if (v->size.hi < v->size.lo) v->size.hi = v->size.lo;
    v->hidden = gr_set_bool("media.filter.hidden", false);
    v->filters_open = gr_set_bool("media.filters_open", false);
    const wchar_t* s = gr_set_str("media.filter.exts", L"");
    while (s && *s) {
        const wchar_t* e = wcschr(s, L',');
        const size_t n = e ? (size_t)(e - s) : wcslen(s);
        if (n && n < 16) {
            ExtName x;
            memset(&x, 0, sizeof x);
            memcpy(x.s, s, n * sizeof(wchar_t));
            gr_vec_push(&v->exts, x);
        }
        s = e ? e + 1 : NULL;
    }
}

static bool filtering(const View* v) {
    return v->types || v->exts.count || v->size.lo > 0.0f || v->size.hi < 1.0f || v->search.len;
}

/* ---- Model events ------------------------------------------------------------------------------- */

static void on_tree(void* ctx, const GrEvent* e) {
    View* v = (View*)ctx;
    if (e->a != (uint64_t)(uintptr_t)v->tree) return;
    if (v->exts.count) {                     /* new extensions may be among the chosen ones */
        const int n = gr_mt_ext_count(v->tree);
        if (n > v->ext_on_cap) apply(v);
    }
    if (v->panel.shown) gr_panel_damage_all(&v->panel);
}

static void on_devices(void* ctx, const GrEvent* e) {
    View* v = (View*)ctx;
    /* A drive came or went, or its name arrived (window titles changing many times a second don't count) */
    if (v->placed && (e->a & GR_DEV_DRIVES)) gr_mt_sync_drives(v->tree);
}

/* ---- Drawing ------------------------------------------------------------------------------------ */

static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }

static float section(GrUi* ui, float x, float y, float w, const wchar_t* title, const wchar_t* right) {
    GrFont* f = font(ui, 600, GR_SECTION_PX);
    y += gr_px(ui, 14.0f);
    if (f) {
        gr_text(ui->canvas, f, x, y, title, GR_C_TEXT_FAINT, 0.0f);
        if (right) {
            GrFont* r = font(ui, 400, GR_LABEL_PX);
            if (r) gr_text(ui->canvas, r, x + w - gr_font_width(r, right, -1), y, right, GR_C_TEXT_DIM, 0.0f);
        }
    }
    return y + gr_px(ui, 7.0f);
}

/* Chips in rows, wrapping at w; returns the y below them */
typedef struct Flow { GrUi* ui; float x0, x, y, w, h, gap; } Flow;

static GrRectF flow_next(Flow* f, float cw) {
    if (f->x > f->x0 && f->x + cw > f->x0 + f->w) { f->x = f->x0; f->y += f->h + f->gap; }
    GrRectF r = { f->x, f->y, cw, f->h };
    f->x += cw + f->gap;
    return r;
}

static void count_text(uint64_t n, wchar_t* out, int cap) {
    if (n >= 1000000) swprintf(out, cap, L"%.1fM", (double)n / 1e6);
    else if (n >= 10000) swprintf(out, cap, L"%.0fk", (double)n / 1e3);
    else swprintf(out, cap, L"%llu", (unsigned long long)n);
}

static int cmp_ext_files(const void* a, const void* b, void* t) {
    const uint32_t fa = gr_mt_ext_files((const GrMtree*)t, *(const int*)a), fb = gr_mt_ext_files((const GrMtree*)t, *(const int*)b);
    return fa < fb ? 1 : fa > fb ? -1 : *(const int*)a - *(const int*)b;
}

/* qsort without a context argument: the tree is passed through this, on the window's thread */
static const GrMtree* g_sort_tree;
static int cmp_ext(const void* a, const void* b) { return cmp_ext_files(a, b, (void*)g_sort_tree); }

static float draw_filters(View* v, GrUi* ui, float x, float y, float w) {
    GrPanel* p = &v->panel;
    const float ch = gr_px(ui, 22.0f), gap = gr_px(ui, 6.0f);
    wchar_t cnt[16];
    /* Type */
    y = section(ui, x, y, w, L"TYPE", NULL);
    Flow f = { ui, x, x, y, w, ch, gap };
    count_text(gr_mt_files(v->tree), cnt, 16);
    gr_chip(ui, p, gr_id(KIND_TYPE, 0), flow_next(&f, gr_chip_width(ui, L"All", cnt)), L"All", cnt, v->types == 0);
    for (int t = 0; t < GR_MT_FILE_TYPES; ++t) {
        count_text(gr_mt_type_files(v->tree, (GrMtType)t), cnt, 16);
        const wchar_t* name = gr_mt_type_name((GrMtType)t);
        gr_chip(ui, p, gr_id(KIND_TYPE, (uint32_t)t + 1u), flow_next(&f, gr_chip_width(ui, name, cnt)), name, cnt, (v->types >> t) & 1u);
    }
    y = f.y + ch;
    /* Extension: those with files, the most common first; chosen ones always shown */
    const int n = gr_mt_ext_count(v->tree);
    int* order = (int*)malloc((size_t)(n > 0 ? n : 1) * sizeof(int));
    int k = 0;
    for (int e = 1; order && e < n; ++e) if (gr_mt_ext_files(v->tree, e) || ext_wanted(v, gr_mt_ext_name(v->tree, e))) order[k++] = e;
    if (order && k > 1) { g_sort_tree = v->tree; qsort(order, (size_t)k, sizeof(int), cmp_ext); }
    if (k) {
        y = section(ui, x, y, w, L"EXTENSION", NULL);
        f = (Flow){ ui, x, x, y, w, ch, gap };
        int shown = 0;
        for (int i = 0; i < k; ++i) {
            const wchar_t* name = gr_mt_ext_name(v->tree, order[i]);
            const bool on = ext_wanted(v, name);
            if (!v->all_exts && shown >= EXT_SHOWN && !on) continue;
            count_text(gr_mt_ext_files(v->tree, order[i]), cnt, 16);
            gr_chip(ui, p, gr_id(KIND_EXT, (uint32_t)order[i]), flow_next(&f, gr_chip_width(ui, name, cnt)), name, cnt, on);
            shown++;
        }
        if (k > EXT_SHOWN) {
            wchar_t more[32];
            swprintf(more, 32, v->all_exts ? L"Fewer" : L"+%d more", k - shown);
            gr_chip(ui, p, HIT_MORE, flow_next(&f, gr_chip_width(ui, more, NULL)), more, NULL, false);
        }
        y = f.y + ch;
    }
    free(order);
    /* Size */
    wchar_t lo[24], hi[24], range[64];
    if (v->size.lo <= 0.0f && v->size.hi >= 1.0f) wcscpy(range, L"Any size");
    else {
        size_text(size_of(v->size.lo), lo, 24);
        size_text(size_of(v->size.hi), hi, 24);
        if (v->size.lo <= 0.0f) swprintf(range, 64, L"Up to %ls", hi);
        else if (v->size.hi >= 1.0f) swprintf(range, 64, L"%ls or more", lo);
        else swprintf(range, 64, L"%ls \x2013 %ls", lo, hi);
    }
    y = section(ui, x, y, w, L"SIZE", range);
    v->r_range = (GrRectF){ x - gr_px(ui, 2.0f), y, w + gr_px(ui, 4.0f), gr_px(ui, 22.0f) };
    gr_range(ui, p, HIT_RANGE, v->r_range, &v->size);
    y += gr_px(ui, 26.0f);
    gr_switch_row(ui, p, HIT_HIDDEN, (GrRectF){ x, y, w, gr_px(ui, GR_CONTROL_H) }, L"Hidden and system files", v->hidden, true);
    return y + gr_px(ui, GR_CONTROL_H);
}

static GrIconId icon_of(const GrMtNode* n) {
    switch (n->type) {
        case GR_MT_VIDEO: return GR_ICON_FILE_VIDEO;
        case GR_MT_AUDIO: return GR_ICON_FILE_AUDIO;
        case GR_MT_IMAGE: return GR_ICON_FILE_IMAGE;
        case GR_MT_DRIVE: return GR_ICON_DRIVE;
        case GR_MT_FOLDER: case GR_MT_PLACE: return GR_ICON_FOLDER;
        default: return GR_ICON_FILE;
    }
}

static GrColor icon_color(const GrMtNode* n) {
    switch (n->type) {
        case GR_MT_VIDEO: return GR_C_ACCENT_HI;
        case GR_MT_AUDIO: return GR_RGB(0x5BC0EB);
        case GR_MT_IMAGE: return GR_C_OK;
        case GR_MT_SUBTITLE: case GR_MT_PROJECT: return GR_C_WARN;
        case GR_MT_FOLDER: case GR_MT_PLACE: case GR_MT_DRIVE: return GR_C_TEXT_DIM;
        default: return GR_C_TEXT_FAINT;
    }
}

static void draw_rows(View* v, GrUi* ui) {
    GrPanel* p = &v->panel;
    GrCanvas* c = ui->canvas;
    const GrRectF L = v->list;
    uint32_t count;
    const GrMtRow* rows = gr_mt_rows(v->tree, &count);
    v->scroll.view = L.h;
    v->scroll.content = (float)count * v->row_h;
    gr_scroll_clamp(&v->scroll);
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    if (!f) return;
    const float cap = gr_font_cap(f);
    const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(L));
    const uint32_t first = (uint32_t)(v->scroll.pos / v->row_h);
    const uint32_t last = GR_MIN(count, first + (uint32_t)(L.h / v->row_h) + 2u);
    const float indent = gr_px(ui, 14.0f), right = L.x + L.w - gr_px(ui, 10.0f);
    for (uint32_t i = first; i < last; ++i) {
        const GrRectF r = { L.x, L.y + (float)i * v->row_h - v->scroll.pos, L.w, v->row_h };
        const uint32_t id = gr_id(KIND_ROW, i);
        gr_hit_add(p, id, r, GR_CURSOR_ARROW);
        if (!gr_canvas_visible(c, r)) continue;
        const GrMtNode* n = gr_mt_node(v->tree, rows[i].node);
        if (rows[i].node == v->sel) gr_canvas_rect(c, r, p->focused && !v->typing ? GR_RGBA(0x8A69F8, 0x48) : GR_C_SELECTED, 0.0f);
        else if (p->hot == id) gr_canvas_rect(c, r, GR_C_HOVER, 0.0f);
        float x = L.x + gr_px(ui, 8.0f) + indent * (float)rows[i].depth;
        const float base = roundf(r.y + r.h * 0.5f + cap * 0.5f);
        const float box = gr_px(ui, 14.0f);
        if (n->flags & GR_MT_DIR)
            gr_draw_icon(ui, (n->flags & GR_MT_EXPANDED) ? GR_ICON_CHEVRON_DOWN : GR_ICON_CHEVRON_RIGHT, (GrRectF){ x, r.y, box, r.h }, 10.0f, GR_C_TEXT_FAINT);
        x += box;
        gr_draw_icon(ui, icon_of(n), (GrRectF){ x, r.y, box, r.h }, 12.0f, icon_color(n));
        x += box + gr_px(ui, 6.0f);
        wchar_t tail[48] = L"";
        if ((n->flags & GR_MT_LOADING) && !filtering(v)) wcscpy(tail, L"reading\x2026");
        else if (n->flags & GR_MT_ERROR) wcscpy(tail, n->error == ERROR_ACCESS_DENIED ? L"no access" : n->error == ERROR_NOT_READY ? L"not ready" : L"can't read");
        else if (!(n->flags & GR_MT_DIR)) size_text(n->size, tail, 48);
        else if (filtering(v)) {             /* how many below match; "…" while some of it is still being read */
            uint32_t unread = 0;
            const int64_t m = gr_mt_matches(v->tree, rows[i].node, &unread);
            if (m >= 0) {
                wchar_t c[24];
                count_text((uint64_t)m, c, 24);
                swprintf(tail, 48, L"%ls%ls", c, unread ? L"\x2026" : L"");
            }
        }
        float tw = tail[0] ? gr_font_width(f, tail, -1) : 0.0f;
        if (tail[0]) gr_text(c, f, right - tw, base, tail, GR_C_TEXT_FAINT, 0.0f);
        const GrColor col = (n->flags & GR_MT_HIDDEN) ? GR_C_TEXT_DIM : GR_C_TEXT;
        gr_text(c, f, x, base, gr_mt_name(v->tree, rows[i].node), col, fmaxf(gr_px(ui, 20.0f), right - tw - gr_px(ui, 10.0f) - x));
    }
    if (!count) {
        const wchar_t* msg = !filtering(v) ? L"Nothing to show" : gr_mt_searching(v->tree) ? L"Searching\x2026" : L"Nothing matches the filters";
        gr_text(c, f, L.x + gr_px(ui, GR_PAD), L.y + gr_px(ui, 20.0f), msg, GR_C_TEXT_FAINT, 0.0f);
    }
    gr_canvas_clip(c, outer);
    gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, L);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    View* v = view_of(p);
    { uint32_t n; gr_mt_rows(v->tree, &n); }       /* first: the counts the summary shows come with the rows */
    const float pad = gr_px(ui, GR_PAD), x = body.x + pad, w = body.w - pad * 2.0f;
    const float bh = gr_px(ui, GR_CONTROL_H), gap = gr_px(ui, 4.0f);
    v->row_h = gr_px(ui, GR_ROW_H);
    float y = body.y + gr_px(ui, 8.0f);
    /* Search, filters, read again */
    v->r_search = (GrRectF){ x, y, w - (bh + gap) * 3.0f, bh };
    gr_textbox(ui, p, HIT_SEARCH, v->r_search, &v->search, L"Search files", GR_ICON_SEARCH, v->typing && p->focused);
    gr_hit_tip(p, L"Search\nFiles whose name contains these words, in every folder added");
    gr_icon_button(ui, p, HIT_ADD, (GrRectF){ x + w - bh * 3.0f - gap * 2.0f, y, bh, bh }, GR_ICON_PLUS, false);
    gr_hit_tip(p, L"Add a folder\nIts media files (and its subfolders') are listed here, read in the background");
    gr_icon_button(ui, p, HIT_FILTERS, (GrRectF){ x + w - bh * 2.0f - gap, y, bh, bh }, GR_ICON_FILTER, v->filters_open || filtering(v));
    gr_hit_tip(p, L"Filters\nBy type, extension and size");
    gr_icon_button(ui, p, HIT_REFRESH, (GrRectF){ x + w - bh, y, bh, bh }, GR_ICON_REFRESH, false);
    gr_hit_tip(p, L"Read again\nThe folders read from disk once more, for files added or removed outside Greedy");
    y += bh;
    if (v->filters_open) y = draw_filters(v, ui, x, y, w);
    /* What is shown, of what is loaded */
    GrFont* f = font(ui, 400, GR_LABEL_PX);
    y += gr_px(ui, 18.0f);
    if (f) {
        wchar_t a[24], b[24], line[128];
        count_text(gr_mt_files(v->tree), a, 24);
        count_text(gr_mt_shown_files(v->tree), b, 24);
        const int reading = gr_mt_loading(v->tree), searching = gr_mt_searching(v->tree);
        wchar_t state[64] = L"";
        if (gr_mt_limited(v->tree)) wcscpy(state, L" \x00B7 item limit reached");
        else if (searching) swprintf(state, 64, L" \x00B7 %d folders to read", searching);
        else if (reading) wcscpy(state, L" \x00B7 reading\x2026");
        if (filtering(v)) swprintf(line, 128, L"%ls of %ls files%ls", b, a, state);
        else swprintf(line, 128, L"%ls files%ls", a, state);
        const wchar_t* clear = L"Clear filters";
        const float cw = filtering(v) ? gr_font_width(f, clear, -1) + gr_px(ui, 10.0f) : 0.0f;
        gr_text(ui->canvas, f, x, y, line, GR_C_TEXT_FAINT, fmaxf(gr_px(ui, 30.0f), w - cw));
        if (filtering(v)) {
            const float cw = gr_font_width(f, clear, -1);
            const GrRectF cr = { x + w - cw, y - gr_px(ui, 12.0f), cw, gr_px(ui, 16.0f) };
            gr_hit_add(p, HIT_CLEAR, cr, GR_CURSOR_HAND);
            gr_text(ui->canvas, f, cr.x, y, clear, p->hot == HIT_CLEAR ? GR_C_ACCENT_HI : GR_C_ACCENT, 0.0f);
        }
    }
    y += gr_px(ui, 8.0f);
    const float line = fmaxf(1.0f, gr_px(ui, 1.0f));
    gr_canvas_rect(ui->canvas, (GrRectF){ body.x, y, body.w, line }, GR_C_LINE, 0.0f);
    y += line;
    v->list = (GrRectF){ body.x, y, body.w, fmaxf(0.0f, body.y + body.h - y) };
    draw_rows(v, ui);
    gr_popup_draw(&v->pop, ui, p, body);
}

/* ---- Folders the user adds ---------------------------------------------------------------------- */

static void save_roots(View* v) {
    wchar_t list[4096] = L"";
    size_t at = 0;
    for (int i = 0; i < gr_mt_root_count(v->tree); ++i) {
        uint32_t node;
        bool drive;
        const wchar_t* path = gr_mt_root_path(v->tree, i, &node, &drive);
        const GrMtNode* n = gr_mt_node(v->tree, node);
        if (drive || !n || n->type == GR_MT_PLACE) continue;
        const size_t len = wcslen(path);
        if (at + len + 2 >= GR_COUNT(list)) break;
        if (at) list[at++] = L'|';
        memcpy(list + at, path, len * sizeof(wchar_t));
        at += len;
        list[at] = 0;
    }
    gr_put_str("media.folders", list);
    gr_event_post(GR_EV_LAYOUT, 0, 0, NULL);
}

static void add_folder(View* v, const wchar_t* path) {
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name && name[1] ? name + 1 : path;
    const uint32_t node = gr_mt_add_root(v->tree, path, name, GR_MT_FOLDER);
    if (node != GR_MT_NONE) { gr_mt_expand(v->tree, node, true); v->sel = node; }
}

static void load_roots(View* v) {
    wchar_t list[4096];
    wcsncpy(list, gr_set_str("media.folders", L""), GR_COUNT(list) - 1u);
    list[GR_COUNT(list) - 1u] = 0;
    for (wchar_t *s = list, *e; s && *s; s = e ? e + 1 : NULL) {
        e = wcschr(s, L'|');
        if (e) *e = 0;
        const wchar_t* name = wcsrchr(s, L'\\');
        gr_mt_add_root(v->tree, s, name && name[1] ? name + 1 : s, GR_MT_FOLDER);
    }
}

/* The system's folder picker */
static void pick_folder(View* v) {
    const HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* d = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&d))) {
        DWORD o = 0;
        d->lpVtbl->GetOptions(d, &o);
        d->lpVtbl->SetOptions(d, o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        d->lpVtbl->SetTitle(d, L"Add a folder to the Media Browser");
        if (SUCCEEDED(d->lpVtbl->Show(d, GetActiveWindow()))) {
            IShellItem* it = NULL;
            if (SUCCEEDED(d->lpVtbl->GetResult(d, &it))) {
                PWSTR path = NULL;
                if (SUCCEEDED(it->lpVtbl->GetDisplayName(it, SIGDN_FILESYSPATH, &path)) && path) {
                    add_folder(v, path);
                    save_roots(v);
                    CoTaskMemFree(path);
                }
                it->lpVtbl->Release(it);
            }
        }
        d->lpVtbl->Release(d);
    }
    if (SUCCEEDED(init)) CoUninitialize();
}

/* ---- Input -------------------------------------------------------------------------------------- */

static int row_of(View* v, uint32_t node) {
    uint32_t n;
    const GrMtRow* rows = gr_mt_rows(v->tree, &n);
    for (uint32_t i = 0; i < n; ++i) if (rows[i].node == node) return (int)i;
    return -1;
}

static void show_row(View* v, int i) {
    const float top = (float)i * v->row_h, bottom = top + v->row_h;
    if (top < v->scroll.pos) v->scroll.pos = top;
    else if (bottom > v->scroll.pos + v->list.h) v->scroll.pos = bottom - v->list.h;
    gr_scroll_clamp(&v->scroll);
}

static void toggle(View* v, uint32_t node) {
    const GrMtNode* n = gr_mt_node(v->tree, node);
    if (n && (n->flags & GR_MT_DIR)) gr_mt_expand(v->tree, node, !(n->flags & GR_MT_EXPANDED));
}

/* What can be done with the selected file or folder */
static void preview(View* v) {
    GrPreviewSource s;
    wchar_t path[MAX_PATH];
    if (gr_mt_path(v->tree, v->sel, path, MAX_PATH) > 0 && gr_preview_of_file(path, &s)) gr_preview_show(&s);
}

static void remove_folder(View* v) {             /* it leaves the list (nothing on disk is touched) */
    const GrMtNode* n = gr_mt_node(v->tree, v->sel);
    if (!n || !(n->flags & GR_MT_ROOT) || n->type != GR_MT_FOLDER) return;
    gr_mt_remove_root(v->tree, v->sel);
    save_roots(v);
}

static void reload(View* v) {
    const GrMtNode* n = gr_mt_node(v->tree, v->sel);
    if (n && !(n->flags & GR_MT_DEAD)) gr_mt_reload(v->tree, (n->flags & GR_MT_DIR) ? v->sel : n->parent);
    gr_mt_sync_drives(v->tree);
}

static void open_menu(View* v, GrRectF at, bool row) {
    const GrMtNode* n = row ? gr_mt_node(v->tree, v->sel) : NULL;
    gr_popup_open(&v->pop, KIND_POP, at, 0);
    GrPopItem* it;
    if (n && !(n->flags & GR_MT_DIR)) {
        const bool media = n->type == GR_MT_IMAGE || n->type == GR_MT_VIDEO || n->type == GR_MT_AUDIO;
        it = gr_popup_add(&v->pop, L"Preview", CMD_PREVIEW, media);
        if (it) { it->icon = GR_ICON_EYE; wcscpy(it->detail, L"Enter"); }
        const GrScene* sc = gr_scene_get(gr_studio(), gr_studio_edited());
        const GrScene* live = sc && sc->draft_of ? gr_scene_get(gr_studio(), sc->draft_of) : sc;
        it = gr_popup_add(&v->pop, L"Add to the scene", CMD_ADD, media && sc);
        if (it) { it->icon = GR_ICON_PLUS; swprintf(it->detail, 48, L"%.40ls", live ? live->name : L""); }
    } else if (n) {
        it = gr_popup_add(&v->pop, (n->flags & GR_MT_EXPANDED) ? L"Close" : L"Open", CMD_OPEN, true);
        if (it) { it->icon = GR_ICON_FOLDER; wcscpy(it->detail, L"Enter"); }
    }
    if (n) {
        it = gr_popup_add(&v->pop, L"Show in Explorer", CMD_SHOW, true);
        if (it) it->icon = GR_ICON_WINDOW;
        it = gr_popup_add(&v->pop, L"Read again", CMD_RELOAD, true);
        if (it) { it->icon = GR_ICON_REFRESH; wcscpy(it->detail, L"F5"); }
        if ((n->flags & GR_MT_ROOT) && n->type == GR_MT_FOLDER) {
            it = gr_popup_add(&v->pop, L"Take out of the list", CMD_REMOVE, true);
            if (it) { it->icon = GR_ICON_TRASH; wcscpy(it->detail, L"Del"); wcscpy(it->tip, L"The folder leaves this list. Nothing on disk is touched"); }
        }
    }
    it = gr_popup_add(&v->pop, L"Add a folder\x2026", CMD_FOLDER, true);
    if (it) it->icon = GR_ICON_PLUS;
    gr_panel_damage_all(&v->panel);
}

static void run(View* v, int cmd) {
    wchar_t path[MAX_PATH], args[MAX_PATH + 16];
    switch (cmd) {
        case CMD_PREVIEW: preview(v); break;
        case CMD_ADD: {
            GrProduction* P = gr_studio();
            const GrObjId scene = gr_studio_edited();
            const GrObjId src = gr_scene_get(P, scene) && gr_mt_path(v->tree, v->sel, path, MAX_PATH) > 0 ? gr_compose_source(P, 0, path) : 0;
            const GrObjId l = src ? gr_compose_add(P, scene, src) : 0;
            if (l) gr_select_object(GR_OBJ_LAYER, l, scene);
            break;
        }
        case CMD_OPEN: toggle(v, v->sel); break;
        case CMD_SHOW:
            if (gr_mt_path(v->tree, v->sel, path, MAX_PATH) <= 0) break;
            swprintf(args, GR_COUNT(args), L"/select,\"%ls\"", path);
            ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
            break;
        case CMD_RELOAD: reload(v); break;
        case CMD_REMOVE: remove_folder(v); break;
        case CMD_FOLDER: pick_folder(v); break;
        default: break;
    }
}

static void context(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    gr_popup_close(&v->pop);
    gr_panel_damage_all(p);
    if (!gr_rectf_has(v->list, x, y)) return;
    uint32_t n;
    const GrMtRow* rows = gr_mt_rows(v->tree, &n);
    const uint32_t i = gr_id_index(id);
    const bool row = gr_id_kind(id) == KIND_ROW && i < n;
    if (row) {
        wchar_t path[MAX_PATH];
        v->sel = rows[i].node;
        v->typing = false;
        if (gr_mt_path(v->tree, v->sel, path, MAX_PATH) > 0) gr_select_file(path);
    }
    open_menu(v, (GrRectF){ x, y, 1.0f, 1.0f }, row);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)ctrl;
    View* v = view_of(p);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) { if (cmd >= 0) run(v, cmd); gr_panel_damage_all(p); return; }
    v->px = x;
    v->py = y;
    const bool was_typing = v->typing;
    v->typing = id == HIT_SEARCH;
    if (was_typing != v->typing) gr_panel_damage(p, v->r_search);
    switch (gr_id_kind(id)) {
        case KIND_TYPE: {
            const uint32_t t = gr_id_index(id);
            v->types = t == 0 ? 0 : v->types ^ (1u << (t - 1u));
            filter_changed(v);
            return;
        }
        case KIND_EXT:
            toggle_ext(v, gr_mt_ext_name(v->tree, (int)gr_id_index(id)));
            filter_changed(v);
            return;
        case KIND_ROW: {
            uint32_t n;
            const GrMtRow* rows = gr_mt_rows(v->tree, &n);
            const uint32_t i = gr_id_index(id);
            if (i >= n) return;
            const uint32_t node = rows[i].node;
            v->sel = node;
            {   /* Greedy's selection: Properties shows the file */
                wchar_t path[MAX_PATH];
                if (gr_mt_path(v->tree, node, path, MAX_PATH) > 0) gr_select_file(path);
            }
            /* A click anywhere on a folder opens or closes it; the second click of a double click doesn't undo the first */
            (void)x;
            if (clicks == 1) toggle(v, node);
            const GrMtNode* mn = gr_mt_node(v->tree, node);
            if (clicks == 2 && mn && !(mn->flags & GR_MT_DIR)) preview(v);      /* a file: to the Preview */
            gr_panel_damage(p, v->list);
            return;
        }
    }
    switch (id) {
        case HIT_SEARCH:  gr_textbox_click(&v->search, &p->ui, v->r_search, x, shift, clicks); gr_panel_damage(p, v->r_search); break;
        case HIT_FILTERS: v->filters_open = !v->filters_open; save(v); gr_panel_damage_all(p); break;
        case HIT_ADD:     break;                 /* on release: the picker is modal */
        case HIT_REFRESH: reload(v); break;
        case HIT_HIDDEN:  v->hidden = !v->hidden; filter_changed(v); break;
        case HIT_MORE:    v->all_exts = !v->all_exts; gr_panel_damage_all(p); break;
        case HIT_CLEAR:
            v->types = 0; v->exts.count = 0; v->size = (GrRange){ 0.0f, 1.0f };
            gr_textbox_set(&v->search, L"");
            filter_changed(v);
            break;
        case HIT_SCROLL:  gr_scroll_press(&v->scroll, &p->ui, v->list, y); gr_panel_damage(p, v->list); break;
        case HIT_RANGE:
            v->range_which = gr_range_nearest(&v->size, v->r_range, &p->ui, x);
            if (gr_range_drag(&v->size, v->r_range, &p->ui, v->range_which, x)) filter_changed(v);
            break;
        case HIT_RANGE + 1: case HIT_RANGE + 2: v->range_which = (int)(id - HIT_RANGE); break;
    }
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    if (gr_dnd_end(p, x, y)) return;
    if (id == HIT_ADD && inside) pick_folder(view_of(p));
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    View* v = view_of(p);
    if (gr_id_kind(id) == KIND_ROW) {
        /* A file dragged out: into a scene, its layers... */
        const GrMtNode* n = gr_mt_node(v->tree, v->sel);
        if (!gr_dnd_active(p) && fabsf(x - v->px) + fabsf(y - v->py) > gr_px(&p->ui, 6.0f) && n && !(n->flags & GR_MT_DIR) &&
            (n->type == GR_MT_IMAGE || n->type == GR_MT_VIDEO || n->type == GR_MT_AUDIO)) {
            GrDragItem d;
            memset(&d, 0, sizeof d);
            d.kind = GR_DRAG_FILE;
            if (gr_mt_path(v->tree, v->sel, d.path, MAX_PATH) > 0) {
                const wchar_t* slash = wcsrchr(d.path, L'\\');
                wcsncpy(d.name, slash ? slash + 1 : d.path, 127);
                gr_dnd_begin(p, &d);
            }
        }
        gr_dnd_move(p, x, y);
        return;
    }
    if (id == HIT_SEARCH) { gr_textbox_drag(&v->search, &p->ui, v->r_search, x); gr_panel_damage(p, v->r_search); }
    else if (id == HIT_SCROLL) { if (gr_scroll_drag(&v->scroll, &p->ui, v->list, y)) gr_panel_damage(p, v->list); }
    else if (id >= HIT_RANGE && id <= HIT_RANGE + 2) { if (gr_range_drag(&v->size, v->r_range, &p->ui, v->range_which, x)) filter_changed(v); }
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    View* v = view_of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    if (!gr_rectf_has(v->list, x, y)) return false;
    if (gr_scroll_by(&v->scroll, dy)) gr_panel_damage(p, v->list);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    View* v = view_of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (ctrl && vk == 'F') { v->typing = true; v->search.anchor = 0; v->search.caret = v->search.len; gr_panel_damage(p, v->r_search); return true; }
    if (v->typing) {
        if (vk == VK_ESCAPE) {
            if (v->search.len) { gr_textbox_set(&v->search, L""); filter_changed(v); }
            else { v->typing = false; gr_panel_damage_all(p); }
            return true;
        }
        if (vk == VK_DOWN || vk == VK_RETURN) { v->typing = false; gr_panel_damage_all(p); return true; }
        bool moved = false;
        if (gr_textbox_key(&v->search, vk, ctrl, shift, &moved)) { filter_changed(v); return true; }
        if (moved) { gr_panel_damage(p, v->r_search); return true; }
        return vk != VK_TAB && vk != VK_F5;
    }
    uint32_t n;
    const GrMtRow* rows = gr_mt_rows(v->tree, &n);
    if (!n) return false;
    int i = row_of(v, v->sel);
    const int page = GR_MAX(1, (int)(v->list.h / v->row_h) - 1);
    const GrMtNode* node = i >= 0 ? gr_mt_node(v->tree, rows[i].node) : NULL;
    switch (vk) {
        case VK_UP:    i = i < 0 ? 0 : GR_MAX(0, i - 1); break;
        case VK_DOWN:  i = i < 0 ? 0 : GR_MIN((int)n - 1, i + 1); break;
        case VK_PRIOR: i = GR_MAX(0, i - page); break;
        case VK_NEXT:  i = GR_MIN((int)n - 1, (i < 0 ? 0 : i) + page); break;
        case VK_HOME:  i = 0; break;
        case VK_END:   i = (int)n - 1; break;
        case VK_RIGHT:
            if (node && (node->flags & GR_MT_DIR)) {
                if (!(node->flags & GR_MT_EXPANDED)) gr_mt_expand(v->tree, rows[i].node, true);
                else if (i + 1 < (int)n && rows[i + 1].depth > rows[i].depth) i++;
            }
            break;
        case VK_LEFT:
            if (node && (node->flags & GR_MT_DIR) && (node->flags & GR_MT_EXPANDED)) gr_mt_expand(v->tree, rows[i].node, false);
            else if (i > 0) { const uint16_t d = rows[i].depth; while (i > 0 && rows[i].depth >= d) i--; }
            break;
        case VK_RETURN: if (node && (node->flags & GR_MT_DIR)) toggle(v, rows[i].node); else if (node) { v->sel = rows[i].node; preview(v); } break;
        case VK_F5:     if (node) gr_mt_reload(v->tree, (node->flags & GR_MT_DIR) ? rows[i].node : node->parent); break;
        case VK_DELETE:                      /* a folder the user added leaves the list (nothing on disk is touched) */
            if (node && (node->flags & GR_MT_ROOT) && node->type == GR_MT_FOLDER) {
                v->sel = rows[i].node;
                remove_folder(v);
                rows = gr_mt_rows(v->tree, &n);
                if (!n) return true;
                i = GR_MIN(i, (int)n - 1);
            }
            break;
        default: return false;
    }
    rows = gr_mt_rows(v->tree, &n);
    if (i >= 0 && (uint32_t)i < n) { v->sel = rows[i].node; show_row(v, i); }
    gr_panel_damage(p, v->list);
    return true;
}

static bool chr(GrPanel* p, wchar_t c) {
    View* v = view_of(p);
    if (!v->typing) {
        if (c < 32) return false;
        v->typing = true;                    /* typing anywhere in the list searches */
    }
    if (gr_textbox_char(&v->search, c)) { filter_changed(v); return true; }
    return c >= 32;
}

static void visible(GrPanel* p, bool on) {
    View* v = view_of(p);
    if (on && !v->placed) {
        v->placed = true;
        gr_mt_add_places(v->tree);
        load_roots(v);
        apply(v);
    }
}

GrPanel* gr_media_panel_create(void) {
    View* v = (View*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->tree = gr_mt_create();
    if (!v->tree) { free(v); return NULL; }
    v->size = (GrRange){ 0.0f, 1.0f };
    v->sel = GR_MT_NONE;
    load(v);
    v->sub_tree = gr_event_subscribe(gr_mt_topic(), on_tree, v);
    v->sub_dev = gr_event_subscribe(GR_EV_DEVICES, on_devices, v);
    GrPanel* p = &v->panel;
    p->id = "media";
    p->title = L"Media Browser";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->release = release;
    p->drag = drag;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->visible = visible;
    p->context = context;
    return p;
}

void gr_media_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    gr_event_unsubscribe(v->sub_tree);
    gr_event_unsubscribe(v->sub_dev);
    gr_mt_destroy(v->tree);
    gr_vec_free(&v->exts);
    free(v->ext_on);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
