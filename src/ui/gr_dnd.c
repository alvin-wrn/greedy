#include "ui/gr_dnd.h"
#include "ui/gr_theme.h"
#include <string.h>
#include <wchar.h>

static struct {
    GrDndHost  host;
    GrPanel*   from;                /* NULL: nothing is dragged */
    GrPanel*   over;                /* the panel it is over */
    GrDragItem item;
    bool       ok;                  /* it can be dropped there */
    HWND       label;
} D;

void gr_dnd_init(const GrDndHost* host) { D.host = *host; }

/* ---- The label under the mouse: a window of its own, so it goes over every window and never gets in the
   mouse's way ---- */

static COLORREF cr(GrColor c) { return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); }

static LRESULT CALLBACK label_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        const UINT dpi = GetDpiForWindow(h);
        HBRUSH bg = CreateSolidBrush(cr(GR_C_PANEL));
        HPEN pen = CreatePen(PS_SOLID, MulDiv(1, (int)dpi, 96), cr(D.ok ? GR_C_ACCENT : GR_C_LINE));
        HGDIOBJ ob = SelectObject(dc, bg), op = SelectObject(dc, pen);
        Rectangle(dc, r.left, r.top, r.right, r.bottom);
        HFONT f = CreateFontW(-MulDiv(12, (int)dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, cr(D.ok ? GR_C_TEXT : GR_C_TEXT_DIM));
        InflateRect(&r, -MulDiv(10, (int)dpi, 96), 0);
        DrawTextW(dc, D.item.name, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, of);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(f);
        DeleteObject(pen);
        DeleteObject(bg);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void label_show(POINT at) {
    if (!D.label) {
        static bool known;
        if (!known) {
            WNDCLASSW wc;
            memset(&wc, 0, sizeof wc);
            wc.lpfnWndProc = label_proc;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.lpszClassName = L"GreedyDrag";
            known = RegisterClassW(&wc) != 0;
        }
        D.label = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"GreedyDrag", L"", WS_POPUP,
                                  at.x, at.y, 10, 10, D.host.owner, NULL, GetModuleHandleW(NULL), NULL);
        if (!D.label) return;
        SetLayeredWindowAttributes(D.label, 0, 235, LWA_ALPHA);
    }
    const UINT dpi = GetDpiForWindow(D.label);
    SIZE sz = { 0, 0 };
    HDC dc = GetDC(D.label);
    HFONT f = CreateFontW(-MulDiv(12, (int)dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ of = SelectObject(dc, f);
    GetTextExtentPoint32W(dc, D.item.name, (int)wcslen(D.item.name), &sz);
    SelectObject(dc, of);
    DeleteObject(f);
    ReleaseDC(D.label, dc);
    const int w = GR_MIN((int)sz.cx, MulDiv(260, (int)dpi, 96)) + MulDiv(22, (int)dpi, 96), h = MulDiv(28, (int)dpi, 96);
    SetWindowPos(D.label, HWND_TOPMOST, at.x + MulDiv(14, (int)dpi, 96), at.y + MulDiv(16, (int)dpi, 96), w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

/* ---- The drag ---- */

static bool tell(GrPanel* p, GrDropPhase phase, float x, float y) { return p && gr_panel_drop(p, &D.item, (int)phase, x, y); }

static void leave(void) {
    if (D.over) tell(D.over, GR_DROP_LEAVE, 0.0f, 0.0f);
    D.over = NULL;
    D.ok = false;
}

static void finish(void) {
    if (D.label) { DestroyWindow(D.label); D.label = NULL; }
    D.from = NULL;
    SetCursor(LoadCursorW(NULL, IDC_ARROW));
}

bool gr_dnd_begin(GrPanel* from, const GrDragItem* item) {
    if (D.from || !D.host.panel_at) return false;
    D.from = from;
    D.item = *item;
    D.over = NULL;
    D.ok = false;
    return true;
}

bool gr_dnd_active(const GrPanel* from) { return D.from && D.from == from; }

bool gr_dnd_elsewhere(const GrPanel* from) { return gr_dnd_active(from) && D.over; }

void gr_dnd_cancel(void) {
    if (!D.from) return;
    leave();
    finish();
}

void gr_dnd_move(GrPanel* from, float x, float y) {
    if (!gr_dnd_active(from)) return;
    if (GetAsyncKeyState(VK_ESCAPE) < 0) { gr_dnd_cancel(); return; }
    POINT s;
    if (!D.host.to_screen(D.host.ctx, from, x, y, &s)) return;
    float tx = 0.0f, ty = 0.0f;
    GrPanel* p = D.host.panel_at(D.host.ctx, s, &tx, &ty);
    if (p == from) p = NULL;
    if (p != D.over) { leave(); D.over = p; }
    const bool ok = tell(p, GR_DROP_OVER, tx, ty);
    if (ok != D.ok) { D.ok = ok; if (D.label) InvalidateRect(D.label, NULL, TRUE); }
    label_show(s);
    SetCursor(LoadCursorW(NULL, ok || p == NULL ? IDC_ARROW : IDC_NO));
}

bool gr_dnd_end(GrPanel* from, float x, float y) {
    if (!gr_dnd_active(from)) return false;
    POINT s;
    float tx = 0.0f, ty = 0.0f;
    GrPanel* p = D.host.to_screen(D.host.ctx, from, x, y, &s) ? D.host.panel_at(D.host.ctx, s, &tx, &ty) : NULL;
    if (p != D.over) leave();
    D.over = NULL;
    finish();                       /* first: what is dropped may open something */
    if (p && p != from) tell(p, GR_DROP_HERE, tx, ty);
    return true;
}
