#include "ui/gr_tooltip.h"
#include "engine/gr_signals.h"
#include "app/gr_panelwin.h"
#include "app/gr_frame.h"
#include "base/gr_log.h"
#include <string.h>

#define MIN_W_DIP 240
#define MIN_H_DIP 180
#define TIMER_LOOK 1                /* occluded: looked at again */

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

/* Something to draw: a frame is asked for, and drawn when its message comes (see gr_pace.h) */
static void frame_kick(GrPanelWin* p) {
    if (!gr_recti_empty(p->damage) && !p->damage_since) p->damage_since = gr_clock_ticks();
    if (!p->hwnd || !p->swap.sc || p->minimized || p->occluded || p->swap.pending || gr_recti_empty(p->damage)) return;
    gr_framestat_damage(&p->fstat);
    if (p->frame_token || !p->swap.waitable) {
        /* A full queue refuses it: then nothing is on its way, and the next kick (or the watchdog) tries again */
        if (!p->draw_posted) p->draw_posted = PostMessageW(p->hwnd, WM_GR_DRAW, 0, 0) != 0;
        return;
    }
    gr_pace_arm(&p->pace);
}

void gr_panelwin_kick(GrPanelWin* p) { frame_kick(p); }

/* Inside a flood of sent messages (gr_pace_sent): drawn now if it has waited more than a few frames */
void gr_panelwin_unstarve(GrPanelWin* p, int64_t now) {
    if (!gr_panelwin_wants_frame(p) || !p->damage_since || gr_clock_ticks_ms(now - p->damage_since) < 40.0) return;
    if (p->pace.armed && p->pace.took && gr_pace_cancel(&p->pace)) p->frame_token = true;
    if (p->frame_token || !p->swap.waitable) gr_panelwin_render(p);
}

/* The watchdog (the main window's timer): something has waited too long to be drawn. Every message this
   relies on can be lost to a full queue or a missed signal; whatever it was, the window starts over. */
void gr_panelwin_watch(GrPanelWin* p, int64_t now) {
    if (!p->hwnd || gr_recti_empty(p->damage)) { p->damage_since = 0; p->healed = false; return; }
    if (!p->damage_since) { p->damage_since = now; return; }
    if (!p->swap.sc || p->minimized || p->occluded || !p->host.dev) return;   /* not meant to draw now */
    const double age = gr_clock_ticks_ms(now - p->damage_since);
    if (age < 250.0) return;
    p->draw_posted = false;
    if (p->pace.armed && p->pace.took && gr_pace_cancel(&p->pace)) p->frame_token = true;   /* signalled, message lost */
    if (p->swap.pending && (!p->pace.retry_armed || p->pace.retry_lost)) {
        /* Its retry message was lost: tried here and now (refused again, the swap chain signals anew) */
        InterlockedExchange(&p->pace.retry_lost, 0);
        p->pace.retry_armed = false;
        if (gr_swap_retry(&p->swap, p->host.dev) == DXGI_ERROR_WAS_STILL_DRAWING) gr_pace_retry_on(&p->pace, p->swap.retry);
        else p->frame_token = false;
    }
    InterlockedExchange(&p->pace.lost, 0);
    if (age >= 1000.0) {
        /* Still nothing: a frame drawn now, without waiting for anything (the present never blocks) */
        gr_pace_retry_off(&p->pace);
        gr_pace_cancel(&p->pace);
        p->swap.pending = false;
        p->frame_token = true;
    }
    if (!p->healed) { p->healed = true; gr_log("Frames   %s waited %.0f ms to draw: started over", p->fstat.name ? p->fstat.name : "panel", age); }
    frame_kick(p);
}

void gr_panelwin_invalidate(GrPanelWin* p, GrRectI r) {
    if (!p->hwnd) return;
    if (gr_recti_empty(r)) {
        p->damage = (GrRectI){ 0, 0, p->w, p->h };
        p->full_present = true;
        p->stale_buffers = 2;
    } else {
        r.x0 = GR_MAX(r.x0, 0); r.y0 = GR_MAX(r.y0, 0); r.x1 = GR_MIN(r.x1, p->w); r.y1 = GR_MIN(r.y1, p->h);
        if (gr_recti_empty(r)) return;
        p->damage = gr_recti_union(p->damage, r);
    }
    frame_kick(p);
}

static void invalidate_header(GrPanelWin* p) { gr_panelwin_invalidate(p, gr_recti_of(dock_of(p)->header)); }

bool gr_panelwin_is_open(const GrPanelWin* p) { return p->hwnd != NULL; }

bool gr_panelwin_wants_frame(const GrPanelWin* p) {
    return p->hwnd && p->swap.sc && !p->minimized && !p->occluded && !p->swap.pending && !gr_recti_empty(p->damage);
}

void gr_panelwin_render(GrPanelWin* p) {
    if (!gr_panelwin_wants_frame(p) || !p->host.dev || p->w <= 0 || p->h <= 0) return;
    GrCanvas* c = p->host.canvas;
    GrDevice* d = p->host.dev;
    if (gr_device_behind(d)) return;                          /* the card is busy: drawn when it catches up */
    GrUi ui = ui_of(p);
    const GrRectI damage = p->damage;
    const int64_t t0 = gr_clock_ticks();
    g_gr_drawing++;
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
    const int64_t t1 = gr_clock_ticks();
    gr_canvas_copy(c, d, p->swap.back, copy);
    gr_canvas_target(c, NULL);
    RECT dirty = { drawn.x0, drawn.y0, drawn.x1, drawn.y1 };
    const bool partial = !p->full_present;
    const int64_t t2 = gr_clock_ticks();
    const HRESULT hr = gr_swap_present(&p->swap, d, partial ? &dirty : NULL, partial ? 1 : 0);
    gr_device_frame_sent(d);
    const int64_t t3 = gr_clock_ticks();
    gr_framestat_frame(&p->fstat, gr_clock_ticks_ms(t3 - t0));
    if (g_framestat_on && gr_clock_ticks_ms(t3 - t0) > 8.0)
        gr_log("Stats    slow frame %s: draw %.1f, copy %.1f, present %.1f ms", p->fstat.name, gr_clock_ticks_ms(t1 - t0), gr_clock_ticks_ms(t2 - t1), gr_clock_ticks_ms(t3 - t2));
    /* The card busy: this frame goes out when it has caught up (the frame signal is still this one's) */
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) gr_pace_retry_on(&p->pace, p->swap.retry);
    else p->frame_token = false;
    if (p->swap.occluded && !p->occluded) {
        p->occluded = true;                                   /* covered or off every screen: drawing stops */
        SetTimer(p->hwnd, TIMER_LOOK, 500, NULL);
    }
    p->full_present = false;
    if (p->stale_buffers > 0) p->stale_buffers--;
    p->prev_damage = drawn;
    p->damage = (GrRectI){ 0, 0, 0, 0 };
    p->damage_since = 0;
    p->healed = false;
    g_gr_drawing--;
}

void gr_panelwin_render_now(GrPanelWin* p) {
    if (!p->hwnd || !p->swap.sc) return;
    if (gr_recti_empty(p->damage)) gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
    if (gr_pace_cancel(&p->pace)) p->frame_token = true;       /* never two waits for the same frame */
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

/* ---- Moving it by its header ---------------------------------------------------------------------- */

static void drag_begin(GrPanelWin* p, POINT screen) {
    RECT wr;
    GetWindowRect(p->hwnd, &wr);
    p->dragging = true;
    p->moved = false;
    p->drag_from = wr;
    p->grab = (POINT){ screen.x - wr.left, screen.y - wr.top };
    SetCapture(p->hwnd);
}

static void drag_to(GrPanelWin* p, POINT screen) {
    RECT wr;
    GetWindowRect(p->hwnd, &wr);
    const int x = screen.x - p->grab.x, y = screen.y - p->grab.y;
    if (!p->moved) {
        /* A click on the header moves nothing: only past a few pixels does it start */
        const int slop = (int)(4.0f * scale_of(p));
        if (abs(x - wr.left) < slop && abs(y - wr.top) < slop) return;
        p->moved = true;
    }
    if (x != wr.left || y != wr.top) SetWindowPos(p->hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    emit(p, GR_PANEL_MOVING, screen.x, screen.y);
}

/* Dropped on a screen of another scale: its size there, about the mouse, once */
static void take_scale(GrPanelWin* p) {
    const UINT dpi = GetDpiForWindow(p->hwnd);
    if (!dpi || dpi == p->dpi) return;
    RECT wr;
    GetWindowRect(p->hwnd, &wr);
    const int w = MulDiv(wr.right - wr.left, (int)dpi, (int)p->dpi), h = MulDiv(wr.bottom - wr.top, (int)dpi, (int)p->dpi);
    const int x = wr.left + p->grab.x - MulDiv(p->grab.x, (int)dpi, (int)p->dpi), y = wr.top + p->grab.y - MulDiv(p->grab.y, (int)dpi, (int)p->dpi);
    p->rescaling = true;
    p->dpi = dpi;
    SetWindowPos(p->hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    p->rescaling = false;
    gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
}

/* The drag ends (cancel: back where it was). The host may close this window: nothing after it. */
static void drag_end(GrPanelWin* p, bool cancel) {
    if (!p->dragging) return;
    p->dragging = false;
    const bool moved = p->moved;
    p->moved = false;
    if (GetCapture() == p->hwnd) ReleaseCapture();
    take_scale(p);
    if (cancel && moved) {
        SetWindowPos(p->hwnd, NULL, p->drag_from.left, p->drag_from.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        emit(p, GR_PANEL_MOVING, -100000, -100000);              /* nowhere: no dock target */
    }
    if (!moved) return;
    POINT c;
    GetCursorPos(&c);
    if (cancel) c = (POINT){ -100000, -100000 };
    emit(p, GR_PANEL_MOVED, c.x, c.y);
}

static void cursor_for(GrCursor c) {
    static const LPCWSTR ids[] = { IDC_ARROW, IDC_HAND, IDC_IBEAM, IDC_SIZEWE, IDC_CROSS, IDC_SIZENS };
    SetCursor(LoadCursorW(NULL, ids[(int)c < 6 ? (int)c : 0]));
}

static LRESULT proc_body(HWND h, UINT msg, WPARAM wp, LPARAM lp);

/* Every message: timed when measuring (sent ones never pass the loop), and a flood of sent ones
   doesn't hold frames back (gr_pace_sent) */
static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const int64_t t0 = g_framestat_on ? gr_clock_ticks() : 0;
    const LRESULT r = proc_body(h, msg, wp, lp);
    if (g_framestat_on && (InSendMessage() || g_framestat_fetching)) gr_framestat_busy(gr_clock_ticks_ms(gr_clock_ticks() - t0), msg | (g_framestat_fetching ? 0x10000u : 0u));
    gr_pace_sent();
    return r;
}

static LRESULT proc_body(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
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
            /* The empty part of the header moves the window too, by the window's own code (drag_begin) */
            return HTCLIENT;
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
            if (p->dragging) {
                if (!(wp & MK_LBUTTON)) { drag_end(p, false); return 0; }    /* the button went up unseen; may close it */
                POINT s = { (LONG)mx, (LONG)my };
                ClientToScreen(h, &s);
                drag_to(p, s);
                return 0;
            }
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
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            if (p->dragging) { drag_end(p, false); return 0; }                /* may close it */
            int tab;
            const GrDockHit hit = gr_dock_hit(dk, mx, my, &tab);
            if (hit == GR_DOCK_HEADER) {
                if (msg == WM_LBUTTONDBLCLK) { emit(p, GR_PANEL_DOCK, 0, 0); return 0; }   /* may close it */
                POINT s = { (LONG)mx, (LONG)my };
                ClientToScreen(h, &s);
                drag_begin(p, s);
            } else if (hit == GR_DOCK_CLOSE || hit == GR_DOCK_AUX) {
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
        case WM_RBUTTONUP: {
            GrPanel* panel = gr_group_panel(p->group);
            if (panel && !p->dragging && !p->body_down && gr_dock_hit(dk, mx, my, NULL) == GR_DOCK_BODY) {
                if (panel->context) SetFocus(h);
                gr_panel_context(panel, mx, my);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (p->dragging) { drag_end(p, false); return 0; }               /* may close it */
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
            if ((HWND)lp != h && p->dragging) { drag_end(p, false); return 0; }   /* may close it */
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

        case WM_NCRBUTTONUP:
            if (wp == HTCAPTION) return 0;                         /* no window menu for a panel */
            break;

        case WM_SYSKEYDOWN:
            if (wp != VK_MENU && !(lp & (1 << 30)) && gr_signals_key((UINT)wp, false)) return 0;
            break;
        case WM_KEYDOWN: {
            if (p->dragging && wp == VK_ESCAPE) { drag_end(p, true); return 0; }
            GrPanel* panel = gr_group_panel(p->group);
            if (!(lp & (1 << 30)) && gr_signals_key((UINT)wp, panel && panel->typing)) return 0;
            if (panel && panel->focused && gr_panel_key(panel, (UINT)wp, GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0)) return 0;
            emit(p, GR_PANEL_KEY, (LONG)wp, 0);
            return 0;
        }
        case WM_CHAR: {
            GrPanel* panel = gr_group_panel(p->group);
            if (panel && panel->focused) gr_panel_char(panel, (wchar_t)wp);
            return 0;
        }

        case WM_TIMER:
            if (wp == TIMER_LOOK) {
                KillTimer(h, TIMER_LOOK);
                p->occluded = false;
                gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
                return 0;
            }
            break;

        case WM_SIZE:
            p->minimized = wp == SIZE_MINIMIZED;
            p->occluded = false;
            if (p->minimized) return 0;
            p->w = LOWORD(lp);
            p->h = HIWORD(lp);
            /* The same size: buffers, frame signal and a present to try again all stay as they are */
            if (p->swap.sc && p->swap.w == p->w && p->swap.h == p->h) {
                relayout(p);
                gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
                return 0;
            }
            if (p->swap.sc && !gr_swap_resize(&p->swap, p->host.dev, p->w, p->h)) gr_log("Panel    swap chain resize failed");
            /* New buffers, none queued: drawn at once without waiting (as the main window) */
            gr_pace_retry_off(&p->pace);
            gr_pace_cancel(&p->pace);
            if (p->swap.waitable) WaitForSingleObject(p->swap.waitable, 0);
            p->frame_token = true;
            relayout(p);
            gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
            gr_panelwin_render_now(p);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            EndPaint(h, &ps);
            gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });       /* drawn at its next frame: never waits */
            return 0;
        }
        case WM_GR_FRAME:
            if (gr_pace_take(&p->pace, lp)) p->frame_token = true;
            if (p->frame_token) gr_panelwin_render(p);
            return 0;

        case WM_GR_RETRY:
            p->pace.retry_armed = false;
            if (!p->swap.pending || !p->host.dev) return 0;
            if (gr_swap_retry(&p->swap, p->host.dev) == DXGI_ERROR_WAS_STILL_DRAWING) { gr_pace_retry_on(&p->pace, p->swap.retry); return 0; }
            p->frame_token = false;
            frame_kick(p);                                        /* what changed meanwhile */
            return 0;

        case WM_GR_DRAW:
            p->draw_posted = false;
            if (p->frame_token || !p->swap.waitable) gr_panelwin_render(p);
            else frame_kick(p);
            return 0;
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
            /* Dragged across two screens: resized under the mouse it could fall back on the first one, be
               resized again, and so on for ever, inside these very calls. It takes its new size when dropped. */
            if (p->dragging || p->rescaling) return 0;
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
            /* Gone with its owner, or closed: its swap chain goes with it, its pacer first */
            gr_pace_free(&p->pace);
            gr_framestat_remove(&p->fstat);
            KillTimer(h, TIMER_LOOK);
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
    gr_framestat_add(&p->fstat, first && first->id ? first->id : "float");
    /* A tool window owned by the main one: above it, minimised with it, not on the taskbar */
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass, first ? first->title : L"Panel",
                             WS_OVERLAPPED | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_CLIPCHILDREN,
                             outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top, owner, NULL, inst, p);
    if (!h) { gr_framestat_remove(&p->fstat); gr_log("Panel    window could not be made (%lu)", GetLastError()); return false; }
    if (!gr_pace_init(&p->pace, h, 0)) { gr_log("Panel    no frame pacer (%lu)", GetLastError()); DestroyWindow(h); return false; }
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
    /* The button is already down (a header or tab dragged out of a group): the window follows it now */
    POINT c;
    GetCursorPos(&c);
    drag_begin(p, c);
    p->moved = true;
}

void gr_panelwin_device_lost(GrPanelWin* p) {
    gr_pace_bind(&p->pace, NULL);
    gr_pace_retry_off(&p->pace);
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
    gr_pace_bind(&p->pace, p->swap.waitable);
    if (p->swap.waitable) WaitForSingleObject(p->swap.waitable, 0);
    p->frame_token = true;                                    /* a new swap chain: nothing queued */
    gr_panelwin_invalidate(p, (GrRectI){ 0, 0, 0, 0 });
    return true;
}
