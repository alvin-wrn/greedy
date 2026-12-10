#include "ui/gr_tooltip.h"
#include "app/gr_panelwin.h"
#include "app/gr_frame.h"
#include "base/gr_log.h"
#include <string.h>

#define MIN_W_DIP 240
#define MIN_H_DIP 180

static const wchar_t kClass[] = L"GreedyPanel";

static float scale_of(const GrPanelWin* p) { return (float)p->dpi / 96.0f; }

static GrUi ui_of(GrPanelWin* p) {
    GrUi ui = { p->host.canvas, p->host.fonts, p->host.icons, scale_of(p), 1.0f / 60.0f, p->active, p->reduced_motion, p->host.dev, p };
    return ui;
}

static GrDock* dock_of(GrPanelWin* p) { return &p->group->dock; }

static void relayout(GrPanelWin* p) {
    GrUi ui = ui_of(p);
    gr_group_sync(p->group);
    gr_dock_layout(dock_of(p), &ui, (GrRectF){ 0.0f, 0.0f, (float)p->w, (float)p->h });
}

void gr_panelwin_invalidate(GrPanelWin* p, GrRectI r) {
    if (!p->hwnd) return;
    if (gr_recti_empty(r)) {
        p->damage = (GrRectI){ 0, 0, p->w, p->h };
        p->full_present = true;
        p->stale_buffers = 2;
        return;
    }
    r.x0 = GR_MAX(r.x0, 0); r.y0 = GR_MAX(r.y0, 0); r.x1 = GR_MIN(r.x1, p->w); r.y1 = GR_MIN(r.y1, p->h);
    if (!gr_recti_empty(r)) p->damage = gr_recti_union(p->damage, r);
}

static void invalidate_header(GrPanelWin* p) { gr_panelwin_invalidate(p, gr_recti_of(dock_of(p)->header)); }

bool gr_panelwin_is_open(const GrPanelWin* p) { return p->hwnd != NULL; }

bool gr_panelwin_wants_frame(const GrPanelWin* p) {
    return p->hwnd && p->swap.sc && !p->minimized && !gr_recti_empty(p->damage);
}

void gr_panelwin_render(GrPanelWin* p) {
    if (!gr_panelwin_wants_frame(p) || !p->host.dev || p->w <= 0 || p->h <= 0) return;
    GrCanvas* c = p->host.canvas;
    GrDevice* d = p->host.dev;
    GrUi ui = ui_of(p);
    const GrRectI damage = p->damage;
    gr_canvas_target(c, &p->target);
    for (int pass = 0; pass < 2; ++pass) {
        gr_canvas_begin(c, p->w, p->h, damage, GR_C_PANEL);
        relayout(p);
        GrDock* dk = dock_of(p);
        gr_dock_draw(dk, &ui);
        GrPanel* panel = gr_group_panel(p->group);
        if (panel && gr_canvas_visible(c, dk->body)) {
            const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(dk->body));
            gr_panel_draw(panel, &ui, dk->body);
            gr_canvas_clip(c, outer);
        }
        gr_tooltip_draw(&ui, (float)p->w, (float)p->h);
        if (gr_canvas_end(c, d)) break;
    }
    /* As in the main window: this frame's changes and the last one's go to the buffer, the compositor
       hears only of this frame's */
    const GrRectI all = { 0, 0, p->w, p->h };
    const GrRectI drawn = gr_recti_empty(damage) || p->full_present ? all : damage;
    const GrRectI copy = p->stale_buffers > 0 ? all : gr_recti_union(drawn, p->prev_damage);
    gr_canvas_copy(c, d, p->swap.back, copy);
    gr_canvas_target(c, NULL);
    RECT dirty = { drawn.x0, drawn.y0, drawn.x1, drawn.y1 };
    const bool partial = !p->full_present;
    gr_swap_present(&p->swap, partial ? &dirty : NULL, partial ? 1 : 0);
    p->frame_token = false;
    p->full_present = false;
    if (p->stale_buffers > 0) p->stale_buffers--;
    p->prev_damage = drawn;
    p->damage = (GrRectI){ 0, 0, 0, 0 };
}

void gr_panelwin_render_now(GrPanelWin* p) {
    if (!p->hwnd || !p->swap.sc) return;
    if (gr_recti_empty(p->damage)) gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
    if (!p->frame_token && p->swap.waitable)
        p->frame_token = WaitForSingleObjectEx(p->swap.waitable, 40, TRUE) == WAIT_OBJECT_0;
    gr_panelwin_render(p);
}

void gr_panelwin_set_active(GrPanelWin* p, bool active) {
    if (!p->hwnd || p->active == active) return;
    p->active = active;
    gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
}

void gr_panelwin_set_motion(GrPanelWin* p, bool reduced) { p->reduced_motion = reduced; }

static void emit(GrPanelWin* p, GrPanelEvent e, LONG x, LONG y) {
    POINT pt = { x, y };
    if (p->host.event) p->host.event(p->host.ctx, p, e, pt);
}

static void set_hover(GrPanelWin* p, GrDockHit h, int tab) {
    GrDock* d = dock_of(p);
    if (h == d->hover && tab == d->hover_tab) return;
    d->hover = h;
    d->hover_tab = tab;
    invalidate_header(p);
}

static void cursor_for(GrCursor c) {
    static const LPCWSTR ids[] = { IDC_ARROW, IDC_HAND, IDC_IBEAM, IDC_SIZEWE, IDC_CROSS, IDC_SIZENS };
    SetCursor(LoadCursorW(NULL, ids[(int)c < 6 ? (int)c : 0]));
}

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    GrPanelWin* p = (GrPanelWin*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        p = (GrPanelWin*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)p);
        p->hwnd = h;
    }
    if (!p || !p->group) return DefWindowProcW(h, msg, wp, lp);
    GrDock* dk = dock_of(p);
    const float mx = (float)(short)LOWORD(lp), my = (float)(short)HIWORD(lp);
    switch (msg) {
        case WM_NCCALCSIZE:
            return gr_frame_calcsize(h, wp, lp);

        case WM_NCHITTEST: {
            LRESULT def = DefWindowProcW(h, msg, wp, lp);       /* the invisible borders */
            if (def != HTCLIENT) return def;
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            ScreenToClient(h, &pt);
            LRESULT edge = gr_frame_edge(h, pt, p->dpi);
            if (edge != HTNOWHERE) return edge;
            /* The empty part of the header moves the window; tabs and buttons are clicked */
            return gr_dock_hit(dk, (float)pt.x, (float)pt.y, NULL) == GR_DOCK_HEADER ? HTCAPTION : HTCLIENT;
        }
        case WM_NCACTIVATE:
            return DefWindowProcW(h, msg, wp, -1);                /* no caption painted by Windows */

        case WM_ACTIVATE: {
            /* Active or not, the app is, unless the focus went to another app */
            const bool on = LOWORD(wp) != WA_INACTIVE;
            const HWND other = (HWND)lp;
            const bool ours = other && (other == GetWindow(h, GW_OWNER) || GetWindow(other, GW_OWNER) == GetWindow(h, GW_OWNER));
            if (on || !ours) emit(p, GR_PANEL_ACTIVE, on ? 1 : 0, 0);
            break;
        }
        case WM_MOUSEMOVE: {
            if (!p->tracking) {
                TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, h, 0 };
                p->tracking = TrackMouseEvent(&tme) != 0;
            }
            GrPanel* panel = gr_group_panel(p->group);
            if (p->body_down) { if (panel) gr_panel_mouse_move(panel, mx, my); return 0; }
            if (p->tab_down >= 0) {
                const float slop = 6.0f * scale_of(p);
                if (fabsf(mx - (float)p->press.x) >= slop || fabsf(my - (float)p->press.y) >= slop) {
                    const int tab = p->tab_down;
                    p->tab_down = -1;
                    ReleaseCapture();
                    if (p->group->count > 1) emit(p, GR_PANEL_TEAR, tab, 0);    /* that panel into a window of its own */
                    else gr_panelwin_grab(p);                                     /* the only one: the window moves */
                }
                return 0;
            }
            int tab;
            const GrDockHit hit = gr_dock_hit(dk, mx, my, &tab);
            set_hover(p, hit, tab);
            if (panel) { if (hit == GR_DOCK_BODY) gr_panel_mouse_move(panel, mx, my); else gr_panel_mouse_leave(panel); }
            return 0;
        }
        case WM_MOUSELEAVE: {
#ifdef GR_TEST_HOVER
            return 0;           /* test builds driven by posted moves: the real cursor is elsewhere */
#endif
            p->tracking = false;
            set_hover(p, GR_DOCK_NONE, -1);
            GrPanel* panel = gr_group_panel(p->group);
            if (panel && !p->body_down) gr_panel_mouse_leave(panel);
            return 0;
        }
        case WM_NCMOUSEMOVE:
            /* Over the header's caption part: buttons and tabs lose their hover */
            set_hover(p, GR_DOCK_HEADER, -1);
            break;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            int tab;
            const GrDockHit hit = gr_dock_hit(dk, mx, my, &tab);
            if (hit == GR_DOCK_CLOSE || hit == GR_DOCK_AUX) {
                dk->press = hit;
                SetCapture(h);
                invalidate_header(p);
            } else if (hit == GR_DOCK_TAB) {
                if (tab != p->group->active) emit(p, GR_PANEL_TAB, tab, 0);
                p->tab_down = tab;
                p->press = (POINT){ (LONG)mx, (LONG)my };
                SetCapture(h);
            } else if (hit == GR_DOCK_BODY) {
                GrPanel* panel = gr_group_panel(p->group);
                if (panel) {
                    p->body_down = true;
                    SetCapture(h);
                    SetFocus(h);
                    gr_panel_mouse_down(panel, mx, my, msg == WM_LBUTTONDBLCLK ? 2 : 1, GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_CONTROL) < 0);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (p->body_down) {
                p->body_down = false;
                ReleaseCapture();
                GrPanel* panel = gr_group_panel(p->group);
                if (panel) gr_panel_mouse_up(panel, mx, my);
                return 0;
            }
            if (p->tab_down >= 0) { p->tab_down = -1; ReleaseCapture(); return 0; }
            const GrDockHit pressed = dk->press;
            if (pressed == GR_DOCK_NONE) return 0;
            dk->press = GR_DOCK_NONE;
            ReleaseCapture();
            invalidate_header(p);
            if (gr_dock_hit(dk, mx, my, NULL) == pressed) emit(p, pressed == GR_DOCK_CLOSE ? GR_PANEL_CLOSE : GR_PANEL_DOCK, 0, 0);
            return 0;
        }
        case WM_CAPTURECHANGED:
            if ((HWND)lp != h) {
                if (dk->press != GR_DOCK_NONE) { dk->press = GR_DOCK_NONE; invalidate_header(p); }
                p->tab_down = -1;
                if (p->body_down) {
                    p->body_down = false;
                    GrPanel* panel = gr_group_panel(p->group);
                    if (panel && panel->active != GR_HIT_NONE) { gr_panel_damage_hit(panel, panel->active); panel->active = GR_HIT_NONE; }
                }
            }
            break;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(h, &pt);
                GrPanel* panel = gr_group_panel(p->group);
                if (panel && (p->body_down || gr_dock_hit(dk, (float)pt.x, (float)pt.y, NULL) == GR_DOCK_BODY)) {
                    cursor_for(gr_panel_cursor(panel, (float)pt.x, (float)pt.y));
                    return TRUE;
                }
            }
            break;

        case WM_MOUSEWHEEL: {
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            ScreenToClient(h, &pt);
            GrPanel* panel = gr_group_panel(p->group);
            if (panel && gr_rectf_has(dk->body, (float)pt.x, (float)pt.y))
                gr_panel_wheel(panel, (float)pt.x, (float)pt.y, -(float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 48.0f * scale_of(p));
            return 0;
        }
        case WM_NCLBUTTONDBLCLK:
            if (wp == HTCAPTION) { emit(p, GR_PANEL_DOCK, 0, 0); return 0; }
            break;

        case WM_NCRBUTTONUP:
            if (wp == HTCAPTION) return 0;                         /* no window menu for a panel */
            break;

        case WM_KEYDOWN: {
            GrPanel* panel = gr_group_panel(p->group);
            if (panel && panel->focused && gr_panel_key(panel, (UINT)wp, GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0)) return 0;
            emit(p, GR_PANEL_KEY, (LONG)wp, 0);
            return 0;
        }
        case WM_CHAR: {
            GrPanel* panel = gr_group_panel(p->group);
            if (panel && panel->focused) gr_panel_char(panel, (wchar_t)wp);
            return 0;
        }
        case WM_ENTERSIZEMOVE:
            p->moving = true;
            p->moved = false;
            break;

        case WM_MOVING: {
            if (!p->moved) {
                /* Seen through while it is dragged, so what lies under it (where it would dock) shows */
                SetWindowLongPtrW(h, GWL_EXSTYLE, GetWindowLongPtrW(h, GWL_EXSTYLE) | WS_EX_LAYERED);
                SetLayeredWindowAttributes(h, 0, 150, LWA_ALPHA);
            }
            p->moved = true;
            POINT c;
            GetCursorPos(&c);
            emit(p, GR_PANEL_MOVING, c.x, c.y);
            break;
        }
        case WM_EXITSIZEMOVE: {
            p->moving = false;
            if (p->moved) {
                SetWindowLongPtrW(h, GWL_EXSTYLE, GetWindowLongPtrW(h, GWL_EXSTYLE) & ~(LONG_PTR)WS_EX_LAYERED);
                p->moved = false;
                POINT c;
                GetCursorPos(&c);
                emit(p, GR_PANEL_MOVED, c.x, c.y);                 /* may close this window */
            }
            return 0;
        }
        case WM_SIZE:
            p->minimized = wp == SIZE_MINIMIZED;
            if (p->minimized) return 0;
            p->w = LOWORD(lp);
            p->h = HIWORD(lp);
            if (p->swap.sc && !gr_swap_resize(&p->swap, p->host.dev, p->w, p->h)) gr_log("Panel    swap chain resize failed");
            p->frame_token = false;
            relayout(p);
            gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
            gr_panelwin_render_now(p);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            EndPaint(h, &ps);
            gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
            gr_panelwin_render_now(p);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;

        case WM_GETMINMAXINFO: {
            MINMAXINFO* mm = (MINMAXINFO*)lp;
            const UINT dpi = p->dpi ? p->dpi : GetDpiForWindow(h);
            int ow, oh, inset;
            gr_panelwin_outer_for(dpi, MulDiv(MIN_W_DIP, (int)dpi, 96), MulDiv(MIN_H_DIP, (int)dpi, 96), &ow, &oh, &inset);
            mm->ptMinTrackSize.x = ow;
            mm->ptMinTrackSize.y = oh;
            return 0;
        }
        case WM_DPICHANGED: {
            p->dpi = HIWORD(wp);
            const RECT* r = (const RECT*)lp;
            SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
            return 0;
        }
        case WM_CLOSE:
            emit(p, GR_PANEL_CLOSE, 1, 0);
            return 0;

        case WM_DESTROY:
            /* Gone with its owner, or closed: its swap chain goes with it */
            gr_canvas_target_free(&p->target);
            gr_swap_destroy(&p->swap);
            p->hwnd = NULL;
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void gr_panelwin_outer_for(UINT dpi, int w, int h, int* outer_w, int* outer_h, int* left_inset) {
    int x = 0, y = 0;
    gr_frame_outer(dpi, &x, &y, &w, &h);
    *outer_w = w;
    *outer_h = h;
    *left_inset = -x;
}

bool gr_panelwin_open(GrPanelWin* p, const GrPanelHost* host, GrGroup* g, HWND owner, RECT outer) {
    if (p->hwnd) return true;
    static bool registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = kClass;
        wc.style = CS_DBLCLKS;
        if (!RegisterClassExW(&wc)) return false;
        registered = true;
    }
    memset(p, 0, sizeof *p);
    p->host = *host;
    p->group = g;
    p->active = true;
    p->tab_down = -1;
    g->dock.hover = g->dock.press = GR_DOCK_NONE;
    const GrPanel* first = gr_group_panel(g);
    /* A tool window owned by the main one: above it, minimised with it, not on the taskbar */
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass, first ? first->title : L"Panel",
                             WS_OVERLAPPED | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_CLIPCHILDREN,
                             outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top, owner, NULL, inst, p);
    if (!h) { gr_log("Panel    window could not be made (%lu)", GetLastError()); return false; }
    p->dpi = GetDpiForWindow(h);
    gr_frame_style(h);
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT rc;
    GetClientRect(h, &rc);
    p->w = rc.right;
    p->h = rc.bottom;
    relayout(p);
    if (!gr_panelwin_device_new(p, host->dev)) { DestroyWindow(h); return false; }
    /* Hidden from the compositor until its first frame: no flash */
    gr_frame_set_cloaked(h, true);
    ShowWindow(h, SW_SHOW);
    gr_panelwin_render_now(p);
    gr_frame_set_cloaked(h, false);
    return true;
}

void gr_panelwin_close(GrPanelWin* p) {
    if (p->hwnd) DestroyWindow(p->hwnd);
    p->hwnd = NULL;
}

void gr_panelwin_grab(GrPanelWin* p) {
    if (!p->hwnd) return;
    /* SC_MOVE with HTCAPTION: the system's move loop, following the button that is already down */
    PostMessageW(p->hwnd, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
}

void gr_panelwin_device_lost(GrPanelWin* p) {
    gr_canvas_target_free(&p->target);
    gr_swap_destroy(&p->swap);
    p->frame_token = false;
}

bool gr_panelwin_device_new(GrPanelWin* p, GrDevice* d) {
    p->host.dev = d;
    if (!p->hwnd || !d) return false;
    if (!gr_swap_create(&p->swap, d, p->hwnd, GR_MAX(p->w, 1), GR_MAX(p->h, 1))) {
        gr_log("Panel    swap chain could not be made");
        return false;
    }
    gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
    return true;
}
