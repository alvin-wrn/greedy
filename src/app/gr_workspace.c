#include "app/gr_workspace.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_log.h"
#include "base/gr_settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct GrWsGroup {
    GrGroup    g;
    GrPanelWin win;             /* when it floats */
    int        key;
};

#define ZONE_DIP   56.0f        /* a floating group dropped this close to an edge docks there */
#define SLOP_DIP   6.0f         /* a press must move this far to become a drag */

/* ---- Small helpers ------------------------------------------------------------------------------- */

static GrUi ui_of(GrWorkspace* ws) { return ws->host.ui(ws->host.ctx); }

static GrWsPanel* rec_of(GrWorkspace* ws, const GrPanel* p) {
    for (size_t i = 0; i < ws->panels.count; ++i) if (ws->panels.items[i].panel == p) return &ws->panels.items[i];
    return NULL;
}

static GrWsGroup* group_of(GrWorkspace* ws, const GrPanel* p, int* tab) {
    for (int s = 0; s < 2; ++s) {
        const int i = ws->side[s] ? gr_group_find(&ws->side[s]->g, p) : -1;
        if (i >= 0) { if (tab) *tab = i; return ws->side[s]; }
    }
    for (size_t k = 0; k < ws->floats.count; ++k) {
        const int i = gr_group_find(&ws->floats.items[k]->g, p);
        if (i >= 0) { if (tab) *tab = i; return ws->floats.items[k]; }
    }
    return NULL;
}

static bool floating(const GrWsGroup* G) { return G->g.place == GR_PLACE_FLOAT; }

static void inval_main(GrWorkspace* ws, GrRectF r) { if (r.w > 0.0f && r.h > 0.0f) ws->host.invalidate(ws->host.ctx, gr_recti_of(r)); }

static void inval_group(GrWorkspace* ws, GrWsGroup* G) {
    if (floating(G)) gr_panelwin_invalidate(&G->win, (GrRectI){ 0, 0, 0, 0 });
    else inval_main(ws, G->g.dock.rect);
}

/* The docked groups changed size or number: the work area changes with them */
static void layout_changed(GrWorkspace* ws) {
    ws->host.relayout(ws->host.ctx);
    inval_main(ws, ws->area);
}

/* Every panel shown is the active tab of an open group; the rest are hidden (and cost nothing) */
static void visibility(GrWorkspace* ws) {
    for (size_t i = 0; i < ws->panels.count; ++i) {
        GrPanel* p = ws->panels.items[i].panel;
        int tab = -1;
        GrWsGroup* G = group_of(ws, p, &tab);
        const bool on = G && G->g.active == tab && (!floating(G) || G->win.hwnd);
        if (on != p->shown) {
            gr_panel_set_visible(p, on);
            if (on) gr_panel_damage_all(p);
        }
        if (!on && ws->focus == p) ws->focus = NULL;
    }
}

static void layout_saved(GrWorkspace* ws) {
    gr_ws_save(ws);
    gr_event_post(GR_EV_LAYOUT, 0, 0, NULL);
}

static GrWsGroup* new_group(GrPlace place) {
    GrWsGroup* G = (GrWsGroup*)calloc(1, sizeof *G);
    if (!G) return NULL;
    gr_dock_init(&G->g.dock);
    G->g.place = place;
    return G;
}

static void forget_pointers(GrWorkspace* ws, GrWsGroup* G) {
    if (ws->hover == G) ws->hover = NULL;
    if (ws->pressed == G) { ws->pressed = NULL; ws->header_down = false; }
    if (ws->sizing == G) ws->sizing = NULL;
    if (ws->body == G) ws->body = NULL;
}

/* Takes a group out of where it is (a side or the floating list); its window stays */
static void detach(GrWorkspace* ws, GrWsGroup* G) {
    for (int s = 0; s < 2; ++s) if (ws->side[s] == G) { ws->side_w[s] = G->g.dock.width_dip; ws->side[s] = NULL; }
    for (size_t k = 0; k < ws->floats.count; ++k)
        if (ws->floats.items[k] == G) {
            memmove(&ws->floats.items[k], &ws->floats.items[k + 1], (ws->floats.count - k - 1u) * sizeof(GrWsGroup*));
            ws->floats.count--;
            break;
        }
}

static void destroy_group(GrWorkspace* ws, GrWsGroup* G) {
    forget_pointers(ws, G);
    detach(ws, G);
    if (G->win.hwnd) gr_panelwin_close(&G->win);
    free(G);
}

static void remember_window(GrWorkspace* ws, GrWsGroup* G) {
    if (!floating(G) || !G->win.hwnd) return;
    RECT r;
    GetWindowRect(G->win.hwnd, &r);
    for (int i = 0; i < G->g.count; ++i) {
        GrWsPanel* rp = rec_of(ws, G->g.panels[i]);
        if (rp) { rp->float_rect = r; rp->key = G->key; rp->place = GR_PLACE_FLOAT; }
    }
}

/* ---- Damage from panels -------------------------------------------------------------------------- */

static void panel_damage(void* host, GrPanel* p, GrRectF r) {
    GrWorkspace* ws = (GrWorkspace*)host;
    int tab;
    GrWsGroup* G = group_of(ws, p, &tab);
    if (!G || tab != G->g.active) return;
    if (r.w <= 0.0f || r.h <= 0.0f) r = G->g.dock.body;
    if (floating(G)) {
        gr_panelwin_invalidate(&G->win, gr_recti_of(r));
        if (G->win.moving) gr_panelwin_render(&G->win);      /* in its move loop the main loop waits */
    } else {
        inval_main(ws, r);
    }
}

/* ---- Floating and docking ------------------------------------------------------------------------ */

static void win_event(void* ctx, GrPanelWin* w, GrPanelEvent e, POINT pt);

static GrPanelHost win_host(GrWorkspace* ws) {
    GrUi ui = ui_of(ws);
    GrPanelHost h = { ws, win_event, ws->host.device(ws->host.ctx), ui.canvas, ui.fonts, ui.icons };
    return h;
}

/* The group into a window of its own at `outer` (screen) */
static bool float_group(GrWorkspace* ws, GrWsGroup* G, RECT outer) {
    const bool was_side = !floating(G);
    if (was_side) detach(ws, G);
    G->g.place = GR_PLACE_FLOAT;
    if (!G->key) G->key = ++ws->next_key;
    const GrPanelHost host = win_host(ws);
    if (!gr_vec_push(&ws->floats, G) || !gr_panelwin_open(&G->win, &host, &G->g, ws->host.hwnd, outer)) {
        gr_log("Panel    could not float the group");
        detach(ws, G);
        G->g.place = GR_PLACE_RIGHT;
        if (!ws->side[1]) ws->side[1] = G; else free(G);
        visibility(ws);
        return false;
    }
    gr_panelwin_set_motion(&G->win, ws->reduced_motion);
    remember_window(ws, G);
    visibility(ws);
    if (was_side) layout_changed(ws);
    layout_saved(ws);
    return true;
}

/* A floating window the size a docked group has, with the press point of its header under the cursor */
static RECT window_for(GrWorkspace* ws, GrRectF docked, POINT cursor_client, float grab_x, float grab_y) {
    GrUi ui = ui_of(ws);
    const UINT dpi = (UINT)lroundf(ui.scale * 96.0f);
    const int w = (int)docked.w, h = (int)fminf(docked.h, 640.0f * ui.scale);
    int ow, oh, inset;
    gr_panelwin_outer_for(dpi, w, h, &ow, &oh, &inset);
    POINT at = { (LONG)(cursor_client.x - grab_x), (LONG)(cursor_client.y - grab_y) };
    ClientToScreen(ws->host.hwnd, &at);
    RECT r = { at.x - inset, at.y, at.x - inset + ow, at.y + oh };
    return r;
}

/* Where a floating group dropped with the cursor here docks: -1 left, 1 right, 0 nowhere */
static int side_at(GrWorkspace* ws, POINT screen) {
    if (!IsWindowVisible(ws->host.hwnd) || IsIconic(ws->host.hwnd)) return 0;
    POINT c = screen;
    ScreenToClient(ws->host.hwnd, &c);
    ws->host.relayout(ws->host.ctx);
    const GrRectF r = ws->area;
    if ((float)c.y < r.y || (float)c.y >= r.y + r.h) return 0;
    const float zone = ZONE_DIP * ui_of(ws).scale;
    if ((float)c.x >= r.x + r.w - zone && (float)c.x < r.x + r.w + 4.0f) return 1;
    if ((float)c.x <= r.x + zone && (float)c.x > r.x - 4.0f) return -1;
    return 0;
}

/* Where it would go: the group already docked there (it joins it as tabs), or the space it would take */
static GrRectF preview_rect(GrWorkspace* ws, int side) {
    const int s = side < 0 ? 0 : 1;
    if (ws->side[s]) return ws->side[s]->g.dock.rect;
    GrUi ui = ui_of(ws);
    GrDock d;
    gr_dock_init(&d);
    d.width_dip = ws->side_w[s] > 0.0f ? ws->side_w[s] : GR_PANEL_W;
    d.left = side < 0;
    gr_dock_layout(&d, &ui, ws->area);
    return d.rect;
}

static void set_preview(GrWorkspace* ws, int side) {
    if (side == ws->preview) return;
    if (ws->preview) inval_main(ws, preview_rect(ws, ws->preview));
    ws->preview = side;
    if (side) inval_main(ws, preview_rect(ws, side));
    ws->host.render_now(ws->host.ctx);           /* the window is in the system's move loop */
}

static void dock_group(GrWorkspace* ws, GrWsGroup* G, int side) {
    const int s = side < 0 ? 0 : 1;
    ws->preview = 0;
    if (floating(G)) {
        remember_window(ws, G);
        detach(ws, G);
        if (G->win.hwnd) gr_panelwin_close(&G->win);
    }
    for (int i = 0; i < G->g.count; ++i) {
        GrWsPanel* rp = rec_of(ws, G->g.panels[i]);
        if (rp) rp->place = s ? GR_PLACE_RIGHT : GR_PLACE_LEFT;
    }
    GrWsGroup* T = ws->side[s];
    if (T && T != G) {
        /* Joins the group docked there; the panel shown stays the one that came */
        const int first = T->g.count;
        for (int i = 0; i < G->g.count && T->g.count < GR_DOCK_TABS; ++i) T->g.panels[T->g.count++] = G->g.panels[i];
        T->g.active = GR_MIN(first + G->g.active, T->g.count - 1);
        forget_pointers(ws, G);
        free(G);
    } else {
        G->g.place = s ? GR_PLACE_RIGHT : GR_PLACE_LEFT;
        if (ws->side_w[s] > 0.0f) G->g.dock.width_dip = ws->side_w[s];
        ws->side[s] = G;
    }
    visibility(ws);
    layout_changed(ws);
    layout_saved(ws);
    SetForegroundWindow(ws->host.hwnd);
}

/* One panel out of its group into a window of its own */
static GrWsGroup* tear(GrWorkspace* ws, GrWsGroup* G, int tab, RECT outer) {
    if (tab < 0 || tab >= G->g.count) return NULL;
    GrWsGroup* N = new_group(GR_PLACE_FLOAT);
    if (!N) return NULL;
    GrPanel* p = G->g.panels[tab];
    memmove(&G->g.panels[tab], &G->g.panels[tab + 1], (size_t)(G->g.count - tab - 1) * sizeof(GrPanel*));
    G->g.count--;
    if (G->g.active >= G->g.count) G->g.active = G->g.count - 1;
    N->g.panels[0] = p;
    N->g.count = 1;
    inval_group(ws, G);
    if (!floating(G)) layout_changed(ws);
    if (!float_group(ws, N, outer)) return NULL;
    return N;
}

static void close_panel(GrWorkspace* ws, GrPanel* p) {
    int tab;
    GrWsGroup* G = group_of(ws, p, &tab);
    if (!G) return;
    GrWsPanel* rp = rec_of(ws, p);
    if (rp) {
        if (floating(G) && G->win.hwnd) { GetWindowRect(G->win.hwnd, &rp->float_rect); rp->key = G->key; }
        rp->place = G->g.place;
    }
    memmove(&G->g.panels[tab], &G->g.panels[tab + 1], (size_t)(G->g.count - tab - 1) * sizeof(GrPanel*));
    G->g.count--;
    if (G->g.active >= G->g.count) G->g.active = G->g.count - 1;
    if (G->g.active < 0) G->g.active = 0;
    gr_panel_set_visible(p, false);
    if (ws->focus == p) ws->focus = NULL;
    const bool side = !floating(G);
    if (!G->g.count) destroy_group(ws, G);
    else inval_group(ws, G);
    visibility(ws);
    if (side) layout_changed(ws);
    layout_saved(ws);
}

static void select_tab(GrWorkspace* ws, GrWsGroup* G, int tab) {
    if (tab < 0 || tab >= G->g.count || tab == G->g.active) return;
    G->g.active = tab;
    visibility(ws);
    inval_group(ws, G);
    layout_saved(ws);
}

static void win_event(void* ctx, GrPanelWin* w, GrPanelEvent e, POINT pt) {
    GrWorkspace* ws = (GrWorkspace*)ctx;
    GrWsGroup* G = NULL;
    for (size_t k = 0; k < ws->floats.count; ++k) if (&ws->floats.items[k]->win == w) G = ws->floats.items[k];
    if (!G) return;
    switch (e) {
        case GR_PANEL_CLOSE:
            if (pt.x) { while (G->g.count > 1) close_panel(ws, G->g.panels[G->g.count - 1]); }
            close_panel(ws, gr_group_panel(&G->g));
            break;
        case GR_PANEL_DOCK: {
            const GrWsPanel* rp = rec_of(ws, gr_group_panel(&G->g));
            (void)rp;
            dock_group(ws, G, G->g.dock.left ? -1 : 1);
            break;
        }
        case GR_PANEL_MOVING: set_preview(ws, side_at(ws, pt)); break;
        case GR_PANEL_MOVED: {
            const int side = side_at(ws, pt);
            if (side) dock_group(ws, G, side);
            else { set_preview(ws, 0); remember_window(ws, G); layout_saved(ws); }
            break;
        }
        case GR_PANEL_ACTIVE:
            ws->host.active(ws->host.ctx, pt.x != 0);
            break;
        case GR_PANEL_KEY:
            ws->host.key(ws->host.ctx, (UINT)pt.x);
            break;
        case GR_PANEL_TAB:
            select_tab(ws, G, (int)pt.x);
            break;
        case GR_PANEL_TEAR: {
            POINT c;
            GetCursorPos(&c);
            const GrRectF tr = G->g.dock.tab[GR_CLAMP((int)pt.x, 0, GR_DOCK_TABS - 1)];
            RECT wr;
            GetWindowRect(G->win.hwnd, &wr);
            const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
            const LONG gx = (LONG)(tr.x + tr.w * 0.5f);
            RECT outer = { c.x - gx, c.y - (LONG)(tr.h * 0.5f), c.x - gx + ww, c.y - (LONG)(tr.h * 0.5f) + wh };
            GrWsGroup* N = tear(ws, G, (int)pt.x, outer);
            if (N) gr_panelwin_grab(&N->win);
            break;
        }
    }
}

/* ---- Opening, closing, settings ------------------------------------------------------------------ */

void gr_ws_init(GrWorkspace* ws, const GrWsHost* host) {
    memset(ws, 0, sizeof *ws);
    ws->host = *host;
    ws->active = true;
    ws->side_w[0] = ws->side_w[1] = GR_PANEL_W;
}

void gr_ws_free(GrWorkspace* ws) {
    while (ws->floats.count) destroy_group(ws, ws->floats.items[ws->floats.count - 1]);
    for (int s = 0; s < 2; ++s) if (ws->side[s]) destroy_group(ws, ws->side[s]);
    for (size_t i = 0; i < ws->panels.count; ++i) gr_panel_set_visible(ws->panels.items[i].panel, false);
    gr_vec_free(&ws->floats);
    gr_vec_free(&ws->panels);
}

void gr_ws_add(GrWorkspace* ws, GrPanel* p, GrPlace place) {
    GrWsPanel r;
    memset(&r, 0, sizeof r);
    r.panel = p;
    r.place = place;
    char name[48];
    snprintf(name, sizeof name, "panel.%s", p->id);
    p->comp = gr_comp_register(name);
    p->host = ws;
    p->damage = panel_damage;
    gr_vec_push(&ws->panels, r);
}

bool gr_ws_is_open(const GrWorkspace* ws, const GrPanel* p) { return group_of((GrWorkspace*)ws, p, NULL) != NULL; }

/* A good first place for a floating window: beside the right edge of the main window, inside it */
static RECT default_float(GrWorkspace* ws) {
    GrUi ui = ui_of(ws);
    RECT m;
    GetWindowRect(ws->host.hwnd, &m);
    const int w = (int)(GR_PANEL_W * ui.scale), h = (int)(560.0f * ui.scale);
    RECT r = { m.right - w - (int)(48 * ui.scale), m.top + (int)(80 * ui.scale), 0, 0 };
    r.right = r.left + w;
    r.bottom = r.top + h;
    return r;
}

/* A saved window position on this workstation's screens: pulled back onto one if it is off them all */
static RECT on_screen(RECT r) {
    if (MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) return r;
    HMONITOR m = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof mi, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, 0 };
    GetMonitorInfoW(m, &mi);
    const LONG w = GR_MIN(r.right - r.left, mi.rcWork.right - mi.rcWork.left), h = GR_MIN(r.bottom - r.top, mi.rcWork.bottom - mi.rcWork.top);
    RECT o = { mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2, mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2, 0, 0 };
    o.right = o.left + w;
    o.bottom = o.top + h;
    return o;
}

static void open_one(GrWorkspace* ws, GrWsPanel* rp, bool show) {
    GrPanel* p = rp->panel;
    if (rp->place == GR_PLACE_FLOAT) {
        /* With the panels it floated with, if their window is open */
        for (size_t k = 0; rp->key && k < ws->floats.count; ++k) {
            GrWsGroup* G = ws->floats.items[k];
            if (G->key == rp->key && G->g.count < GR_DOCK_TABS) {
                G->g.panels[G->g.count++] = p;
                if (show) G->g.active = G->g.count - 1;
                visibility(ws);
                inval_group(ws, G);
                return;
            }
        }
        GrWsGroup* N = new_group(GR_PLACE_FLOAT);
        if (!N) return;
        N->g.panels[0] = p;
        N->g.count = 1;
        N->key = rp->key ? rp->key : ++ws->next_key;
        if (N->key > ws->next_key) ws->next_key = N->key;
        RECT r = rp->float_rect.right > rp->float_rect.left ? on_screen(rp->float_rect) : default_float(ws);
        {   /* opens at its narrowest, where it was */
            const GrUi ui = ui_of(ws);
            int ow, oh, inset;
            gr_panelwin_outer_for((UINT)lroundf(ui.scale * 96.0f), (int)(GR_PANEL_MIN_W * ui.scale), r.bottom - r.top, &ow, &oh, &inset);
            r.right = r.left + ow;
        }
        if (!float_group(ws, N, r)) return;
        return;
    }
    const int s = rp->place == GR_PLACE_LEFT ? 0 : 1;
    if (!ws->side[s]) {
        ws->side[s] = new_group(s ? GR_PLACE_RIGHT : GR_PLACE_LEFT);
        if (!ws->side[s]) return;
        ws->side[s]->g.dock.width_dip = GR_PANEL_MIN_W;                /* opens at its narrowest */
    }
    GrWsGroup* G = ws->side[s];
    if (G->g.count >= GR_DOCK_TABS) return;
    G->g.panels[G->g.count++] = p;
    if (show || G->g.count == 1) G->g.active = G->g.count - 1;
    visibility(ws);
    layout_changed(ws);
}

void gr_ws_open(GrWorkspace* ws, GrPanel* p, bool open) {
    GrWsPanel* rp = rec_of(ws, p);
    if (!rp || open == gr_ws_is_open(ws, p)) {
        /* Already open: bring it to the front of its group */
        int tab;
        GrWsGroup* G = open ? group_of(ws, p, &tab) : NULL;
        if (G) { select_tab(ws, G, tab); if (floating(G) && G->win.hwnd) SetForegroundWindow(G->win.hwnd); }
        return;
    }
    if (open) { if (!gr_comp_ok(p->comp)) gr_comp_restart(p->comp); open_one(ws, rp, true); layout_saved(ws); }
    else close_panel(ws, p);
}

void gr_ws_save(GrWorkspace* ws) {
    char k[96];
    for (int s = 0; s < 2; ++s) {
        snprintf(k, sizeof k, "dock.%s.width", s ? "right" : "left");
        gr_put_num(k, ws->side[s] ? ws->side[s]->g.dock.width_dip : ws->side_w[s]);
    }
    for (size_t i = 0; i < ws->panels.count; ++i) {
        GrWsPanel* rp = &ws->panels.items[i];
        int tab = -1;
        GrWsGroup* G = group_of(ws, rp->panel, &tab);
        if (G) {
            rp->place = G->g.place;
            if (floating(G)) { remember_window(ws, G); }
        }
        const char* id = rp->panel->id;
        snprintf(k, sizeof k, "panel.%s.open", id);  gr_put_bool(k, G != NULL);
        snprintf(k, sizeof k, "panel.%s.place", id); gr_put_str(k, rp->place == GR_PLACE_LEFT ? L"left" : rp->place == GR_PLACE_FLOAT ? L"float" : L"right");
        snprintf(k, sizeof k, "panel.%s.tab", id);   gr_put_int(k, G ? tab : 0);
        snprintf(k, sizeof k, "panel.%s.shown", id); gr_put_bool(k, G && G->g.active == tab);
        snprintf(k, sizeof k, "panel.%s.group", id); gr_put_int(k, rp->key);
        if (rp->float_rect.right > rp->float_rect.left) { snprintf(k, sizeof k, "panel.%s.window", id); gr_put_rect(k, &rp->float_rect); }
    }
}

typedef struct Pending { GrWsPanel* rp; int order; bool shown; } Pending;

static int by_order(const void* a, const void* b) {
    const Pending* x = (const Pending*)a;
    const Pending* y = (const Pending*)b;
    if (x->rp->place != y->rp->place) return (int)x->rp->place - (int)y->rp->place;
    if (x->rp->key != y->rp->key) return x->rp->key - y->rp->key;
    return x->order - y->order;
}

void gr_ws_restore(GrWorkspace* ws) {
    char k[96];
    for (int s = 0; s < 2; ++s) {
        snprintf(k, sizeof k, "dock.%s.width", s ? "right" : "left");
        ws->side_w[s] = (float)gr_set_num(k, GR_PANEL_W);
    }
    Pending* list = (Pending*)calloc(ws->panels.count + 1u, sizeof(Pending));
    if (!list) return;
    int n = 0;
    for (size_t i = 0; i < ws->panels.count; ++i) {
        GrWsPanel* rp = &ws->panels.items[i];
        const char* id = rp->panel->id;
        snprintf(k, sizeof k, "panel.%s.place", id);
        const wchar_t* pl = gr_set_str(k, NULL);
        if (pl) rp->place = !wcscmp(pl, L"left") ? GR_PLACE_LEFT : !wcscmp(pl, L"float") ? GR_PLACE_FLOAT : GR_PLACE_RIGHT;
        snprintf(k, sizeof k, "panel.%s.group", id);  rp->key = gr_set_int(k, 0);
        if (rp->key > ws->next_key) ws->next_key = rp->key;
        snprintf(k, sizeof k, "panel.%s.window", id); gr_set_rect(k, &rp->float_rect);
        snprintf(k, sizeof k, "panel.%s.open", id);
        if (!gr_set_bool(k, false)) continue;
        list[n].rp = rp;
        snprintf(k, sizeof k, "panel.%s.tab", id);   list[n].order = gr_set_int(k, 0);
        snprintf(k, sizeof k, "panel.%s.shown", id); list[n].shown = gr_set_bool(k, false);
        n++;
    }
    qsort(list, (size_t)n, sizeof(Pending), by_order);
    for (int i = 0; i < n; ++i) open_one(ws, list[i].rp, list[i].shown);
    free(list);
    visibility(ws);
}

/* ---- The main window ----------------------------------------------------------------------------- */

GrRectF gr_ws_layout(GrWorkspace* ws, GrUi* ui, GrRectF area) {
    ws->area = area;
    GrRectF work = area;
    for (int s = 0; s < 2; ++s) {
        GrWsGroup* G = ws->side[s];
        if (!G) continue;
        gr_group_sync(&G->g);
        gr_dock_layout(&G->g.dock, ui, area);
        if (s == 0) { work.x += G->g.dock.rect.w; work.w -= G->g.dock.rect.w; }
        else work.w -= G->g.dock.rect.w;
    }
    work.w = fmaxf(0.0f, work.w);
    return work;
}

void gr_ws_draw(GrWorkspace* ws, GrUi* ui) {
    GrCanvas* c = ui->canvas;
    for (int s = 0; s < 2; ++s) {
        GrWsGroup* G = ws->side[s];
        if (!G || !gr_canvas_visible(c, G->g.dock.rect)) continue;
        gr_dock_draw(&G->g.dock, ui);
        GrPanel* p = gr_group_panel(&G->g);
        if (p && gr_canvas_visible(c, G->g.dock.body)) {
            const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(G->g.dock.body));
            gr_panel_draw(p, ui, G->g.dock.body);
            gr_canvas_clip(c, outer);
        }
    }
    if (ws->preview) {
        const GrRectF r = preview_rect(ws, ws->preview);
        if (gr_canvas_visible(c, r)) gr_canvas_frame(c, r, GR_C_ACCENT_SOFT, 0.0f, fmaxf(1.0f, gr_px(ui, 2.0f)), GR_C_ACCENT);
    }
}

static GrWsGroup* docked_at(GrWorkspace* ws, float x, float y, GrDockHit* hit, int* tab) {
    for (int s = 0; s < 2; ++s) {
        GrWsGroup* G = ws->side[s];
        if (!G) continue;
        const GrDockHit h = gr_dock_hit(&G->g.dock, x, y, tab);
        if (h != GR_DOCK_NONE) { if (hit) *hit = h; return G; }
    }
    if (hit) *hit = GR_DOCK_NONE;
    return NULL;
}

static void inval_chrome(GrWorkspace* ws, GrWsGroup* G) {
    GrRectF r[2];
    gr_dock_chrome(&G->g.dock, r);
    inval_main(ws, r[0]);
    inval_main(ws, r[1]);
}

static void set_hover(GrWorkspace* ws, GrWsGroup* G, GrDockHit h, int tab) {
    if (ws->hover && ws->hover != G) {
        GrWsGroup* old = ws->hover;
        old->g.dock.hover = GR_DOCK_NONE;
        old->g.dock.hover_tab = -1;
        inval_chrome(ws, old);
        GrPanel* p = gr_group_panel(&old->g);
        if (p) gr_panel_mouse_leave(p);
    }
    ws->hover = G;
    if (!G) return;
    GrDock* d = &G->g.dock;
    if (d->hover != h || d->hover_tab != tab) {
        const bool chrome = d->hover != GR_DOCK_BODY || h != GR_DOCK_BODY;
        d->hover = h;
        d->hover_tab = tab;
        if (chrome) inval_chrome(ws, G);
    }
}

bool gr_ws_dragging(const GrWorkspace* ws) { return ws->sizing || ws->header_down || ws->body || ws->pressed; }

bool gr_ws_mouse_move(GrWorkspace* ws, float x, float y) {
    GrUi ui = ui_of(ws);
    if (ws->sizing) {
        gr_dock_drag(&ws->sizing->g.dock, &ui, x, ws->area);
        layout_changed(ws);
        return true;
    }
    if (ws->body) {
        GrPanel* p = gr_group_panel(&ws->body->g);
        if (p) gr_panel_mouse_move(p, x, y);
        return true;
    }
    if (ws->header_down && ws->pressed) {
        const float slop = SLOP_DIP * ui.scale;
        if (fabsf(x - ws->press_x) < slop && fabsf(y - ws->press_y) < slop) return true;
        GrWsGroup* G = ws->pressed;
        const int tab = ws->press_tab;
        ws->header_down = false;
        ws->pressed = NULL;
        ReleaseCapture();
        /* Out by the header: under the cursor, held at the same spot of the header */
        const GrRectF dr = G->g.dock.rect;
        const POINT cur = { (LONG)x, (LONG)y };
        RECT outer = window_for(ws, dr, cur, ws->press_x - dr.x, ws->press_y - dr.y);
        GrWsGroup* moved = NULL;
        if (tab >= 0 && G->g.count > 1) moved = tear(ws, G, tab, outer);
        else if (float_group(ws, G, outer)) moved = G;
        if (moved) {
            ws->host.render_now(ws->host.ctx);     /* the main window without it, before the move loop */
            gr_panelwin_grab(&moved->win);
        }
        return true;
    }
    if (ws->pressed) return true;
    GrDockHit h;
    int tab;
    GrWsGroup* G = docked_at(ws, x, y, &h, &tab);
    set_hover(ws, G, h, tab);
    if (G) {
        GrPanel* p = gr_group_panel(&G->g);
        if (p) { if (h == GR_DOCK_BODY) gr_panel_mouse_move(p, x, y); else gr_panel_mouse_leave(p); }
    }
    return G != NULL;
}

bool gr_ws_mouse_down(GrWorkspace* ws, float x, float y, int clicks) {
    GrDockHit h;
    int tab;
    GrWsGroup* G = docked_at(ws, x, y, &h, &tab);
    GrPanel* before = ws->focus;
    if (!G) {
        if (before) { before->focused = false; gr_panel_damage_all(before); ws->focus = NULL; }
        return false;
    }
    GrDock* d = &G->g.dock;
    switch (h) {
        case GR_DOCK_CLOSE:
        case GR_DOCK_AUX:
            d->press = h;
            ws->pressed = G;
            inval_chrome(ws, G);
            break;
        case GR_DOCK_TAB:
            select_tab(ws, G, tab);
            /* fall through - a tab is also dragged out */
        case GR_DOCK_HEADER:
            ws->pressed = G;
            ws->press_tab = h == GR_DOCK_TAB ? tab : -1;
            ws->header_down = true;
            ws->press_x = x;
            ws->press_y = y;
            break;
        case GR_DOCK_SPLITTER:
            ws->sizing = G;
            d->dragging = true;
            d->drag_offset = x - (d->left ? d->rect.x + d->rect.w : d->rect.x);
            inval_chrome(ws, G);
            break;
        case GR_DOCK_BODY: {
            GrPanel* p = gr_group_panel(&G->g);
            if (p) {
                if (before && before != p) { before->focused = false; gr_panel_damage_all(before); }
                ws->focus = p;
                ws->body = G;
                gr_panel_mouse_down(p, x, y, clicks, GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_CONTROL) < 0);
            }
            break;
        }
        default: break;
    }
    SetCapture(ws->host.hwnd);
    return true;
}

bool gr_ws_mouse_up(GrWorkspace* ws, float x, float y) {
    if (ws->sizing) {
        GrWsGroup* G = ws->sizing;
        ws->sizing = NULL;
        G->g.dock.dragging = false;
        ReleaseCapture();
        inval_chrome(ws, G);
        layout_saved(ws);
        return true;
    }
    if (ws->body) {
        GrWsGroup* G = ws->body;
        ws->body = NULL;
        ReleaseCapture();
        GrPanel* p = gr_group_panel(&G->g);
        if (p) gr_panel_mouse_up(p, x, y);
        return true;
    }
    if (ws->header_down) { ws->header_down = false; ws->pressed = NULL; ReleaseCapture(); return true; }
    if (ws->pressed) {
        GrWsGroup* G = ws->pressed;
        const GrDockHit pressed = G->g.dock.press;
        ws->pressed = NULL;
        G->g.dock.press = GR_DOCK_NONE;
        ReleaseCapture();
        inval_chrome(ws, G);
        int tab;
        if (gr_dock_hit(&G->g.dock, x, y, &tab) == pressed) {
            if (pressed == GR_DOCK_CLOSE) close_panel(ws, gr_group_panel(&G->g));
            else if (pressed == GR_DOCK_AUX) {
                /* Out into a window beside where it was docked, the size it had */
                GrUi ui = ui_of(ws);
                const GrRectF dr = G->g.dock.rect;
                const float off = 24.0f * ui.scale;
                const POINT at = { (LONG)(G->g.dock.left ? dr.x + off : dr.x - off), (LONG)(dr.y + off) };
                float_group(ws, G, window_for(ws, dr, at, 0.0f, 0.0f));
            }
        }
        return true;
    }
    return false;
}

void gr_ws_mouse_leave(GrWorkspace* ws) {
    if (gr_ws_dragging(ws)) return;
    set_hover(ws, NULL, GR_DOCK_NONE, -1);
}

void gr_ws_capture_lost(GrWorkspace* ws) {
    if (ws->sizing) { ws->sizing->g.dock.dragging = false; inval_chrome(ws, ws->sizing); ws->sizing = NULL; }
    if (ws->pressed) { ws->pressed->g.dock.press = GR_DOCK_NONE; inval_chrome(ws, ws->pressed); ws->pressed = NULL; }
    ws->header_down = false;
    if (ws->body) {
        GrPanel* p = gr_group_panel(&ws->body->g);
        if (p && p->active != GR_HIT_NONE) { gr_panel_damage_hit(p, p->active); p->active = GR_HIT_NONE; }
        ws->body = NULL;
    }
}

bool gr_ws_wheel(GrWorkspace* ws, float x, float y, float dy) {
    GrDockHit h;
    GrWsGroup* G = docked_at(ws, x, y, &h, NULL);
    if (!G || h != GR_DOCK_BODY) return false;
    GrPanel* p = gr_group_panel(&G->g);
    return p && gr_panel_wheel(p, x, y, dy);
}

bool gr_ws_key(GrWorkspace* ws, UINT vk, bool ctrl, bool shift) { return ws->focus && gr_panel_key(ws->focus, vk, ctrl, shift); }
bool gr_ws_char(GrWorkspace* ws, wchar_t c) { return ws->focus && gr_panel_char(ws->focus, c); }

bool gr_ws_set_cursor(GrWorkspace* ws, float x, float y) {
    static const LPCWSTR ids[] = { IDC_ARROW, IDC_HAND, IDC_IBEAM, IDC_SIZEWE };
    if (ws->sizing) { SetCursor(LoadCursorW(NULL, IDC_SIZEWE)); return true; }
    GrDockHit h;
    GrWsGroup* G = ws->body ? ws->body : docked_at(ws, x, y, &h, NULL);
    if (!G) return false;
    if (ws->body) h = GR_DOCK_BODY;
    if (h == GR_DOCK_SPLITTER) { SetCursor(LoadCursorW(NULL, IDC_SIZEWE)); return true; }
    if (h != GR_DOCK_BODY) return false;
    GrPanel* p = gr_group_panel(&G->g);
    if (!p) return false;
    const GrCursor c = gr_panel_cursor(p, x, y);
    SetCursor(LoadCursorW(NULL, ids[(int)c < 4 ? (int)c : 0]));
    return true;
}

/* ---- Floating windows ---------------------------------------------------------------------------- */

int gr_ws_frames(GrWorkspace* ws, HANDLE* wait, GrPanelWin** who, int cap) {
    int n = 0;
    for (size_t k = 0; k < ws->floats.count; ++k) {
        GrPanelWin* w = &ws->floats.items[k]->win;
        if (!gr_panelwin_wants_frame(w)) continue;
        if (w->frame_token || !w->swap.waitable) { gr_panelwin_render(w); continue; }
        if (n < cap) { wait[n] = w->swap.waitable; who[n] = w; n++; }
    }
    return n;
}

void gr_ws_set_active(GrWorkspace* ws, bool active) {
    ws->active = active;
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_set_active(&ws->floats.items[k]->win, active);
}

void gr_ws_set_motion(GrWorkspace* ws, bool reduced) {
    ws->reduced_motion = reduced;
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_set_motion(&ws->floats.items[k]->win, reduced);
}

bool gr_ws_owns(const GrWorkspace* ws, HWND h) {
    for (size_t k = 0; k < ws->floats.count; ++k) if (ws->floats.items[k]->win.hwnd == h) return true;
    return false;
}

void gr_ws_device_lost(GrWorkspace* ws) {
    for (size_t k = 0; k < ws->floats.count; ++k) gr_panelwin_device_lost(&ws->floats.items[k]->win);
}

void gr_ws_device_new(GrWorkspace* ws, GrDevice* d) {
    for (size_t k = 0; k < ws->floats.count; ++k) if (ws->floats.items[k]->win.hwnd) gr_panelwin_device_new(&ws->floats.items[k]->win, d);
}
