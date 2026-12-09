#include "app/gr_app.h"
#include "app/gr_frame.h"
#include "base/gr_clock.h"
#include "base/gr_jobs.h"
#include "base/gr_log.h"
#include "base/gr_path.h"
#include "gfx/gr_canvas.h"
#include "gfx/gr_swapchain.h"
#include "hw/gr_hw.h"
#include "ui/gr_statusbar.h"
#include "ui/gr_titlebar.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define WM_GR_MEDIA      (WM_APP + 1)
#define TIMER_OCCLUDED   1
#define MIN_W_DIP        640
#define MIN_H_DIP        400

static const GUID kAcDc  = { 0x5d3e9a59, 0xe9d5, 0x4b00, { 0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48 } };
static const GUID kSaver = { 0xe00958c0, 0xc213, 0x4ace, { 0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5 } };
static const GUID kBatt  = { 0xa7ad8041, 0xb45a, 0x4cae, { 0x87, 0xa3, 0xee, 0xcb, 0xb4, 0x68, 0xa9, 0xe1 } };

enum { ITEM_GPU, ITEM_CPU, ITEM_WORKERS, ITEM_VIDEO, ITEM_RAM, ITEM_FRAME, ITEM_DISPLAY, ITEM_POWER, ITEM_COUNT };

typedef struct App {
    HWND          hwnd;
    GrHw          hw;
    GrDevice      dev;
    bool          has_dev;
    int           ui_gpu;
    GrSwap        swap;
    bool          frame_token;          /* the swap chain's waitable was taken and not yet used */
    bool          full_present;         /* the next present must cover everything */
    int           stale_buffers;        /* swap chain buffers that don't hold the last image yet */
    GrRectI       prev_damage;          /* what the frame before changed: the other buffer lacks it */
    GrCanvas*     canvas;
    GrFonts*      fonts;
    GrIcons*      icons;
    GrTitlebar    title;
    GrStatusItem  items[ITEM_COUNT];
    GrStatusbar   status;
    UINT          dpi;
    int           w, h;
    bool          active, minimized, occluded, shown;
    bool          reduced_motion;
    GrRectI       damage;
    bool          animating;
    GrRectI       anim_area;
    int64_t       last_frame;
    bool          nc_tracking;
    HPOWERNOTIFY  power[3];
    /* measurements */
    uint64_t      frames;
    double        cpu_ms_last, cpu_ms_sum, cpu_ms_max;
    double        redrawn_last, redrawn_sum;  /* share of the window drawn again */
} App;

static App g_app;

/* ---- Small helpers ------------------------------------------------------------------------------- */

static void widen(const char* s, wchar_t* out, int cap) {
    int i = 0;
    for (; s[i] && i < cap - 1; ++i) out[i] = (wchar_t)(unsigned char)s[i];
    out[i] = 0;
}

static float scale_of(const App* a) { return (float)a->dpi / 96.0f; }

static void invalidate(App* a, GrRectI r) {
    GrRectI full = { 0, 0, a->w, a->h };
    if (gr_recti_empty(r)) return;
    r.x0 = GR_MAX(r.x0, 0); r.y0 = GR_MAX(r.y0, 0); r.x1 = GR_MIN(r.x1, full.x1); r.y1 = GR_MIN(r.y1, full.y1);
    a->damage = gr_recti_union(a->damage, r);
}

static void invalidate_all(App* a) {
    a->damage = (GrRectI){ 0, 0, a->w, a->h };
    a->full_present = true;
    a->stale_buffers = 2;
}

static GrRectI titlebar_rect(const App* a) { return (GrRectI){ 0, 0, a->w, (int)ceilf(GR_TITLEBAR_DIP * scale_of(a)) + 1 }; }

static GrRectI statusbar_rect(const App* a) {
    int h = (int)ceilf(GR_STATUSBAR_DIP * scale_of(a)) + 1;
    return (GrRectI){ 0, a->h - h, a->w, a->h };
}

static GrRectI buttons_rect(const App* a) {
    GrRectI t = titlebar_rect(a);
    t.x0 = a->w - (int)ceilf(GR_CAPTION_W * scale_of(a)) * 3 - 2;
    return t;
}

static void read_motion(App* a) {
    BOOL anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    a->reduced_motion = !anim || a->hw.sys.saver;
}

/* ---- Status bar text ----------------------------------------------------------------------------- */

static void set_item(App* a, int id, GrStatusSide side, int priority, GrColor dot, const wchar_t* text) {
    GrStatusItem* it = &a->items[id];
    it->side = side;
    it->priority = priority;
    it->dot = dot;
    wcsncpy(it->text, text, GR_COUNT(it->text) - 1u);
    it->text[GR_COUNT(it->text) - 1u] = 0;
}

static void update_status(App* a) {
    wchar_t t[160], w1[64];
    const GrHw* hw = &a->hw;

    /* Graphics: where the interface is drawn and why, and where heavy work goes */
    const int comp = gr_hw_gpu_for_compute(hw);
    if (!a->has_dev) {
        swprintf(t, GR_COUNT(t), L"No graphics device");
    } else if (a->dev.warp) {
        swprintf(t, GR_COUNT(t), L"UI \x00B7 software rendering");
    } else {
        int d = gr_display_find(&hw->displays, MonitorFromWindow(a->hwnd, MONITOR_DEFAULTTONEAREST));
        bool drives = d >= 0 && hw->displays.d[d].gpu == a->ui_gpu;
        if (comp == a->ui_gpu || comp < 0)
            swprintf(t, GR_COUNT(t), L"%ls \x00B7 UI and compute%ls", a->dev.name, drives ? L" \x00B7 drives this screen" : L"");
        else
            swprintf(t, GR_COUNT(t), L"UI %ls%ls \x00B7 Compute %ls", a->dev.name, drives ? L" (drives this screen)" : L"",
                     hw->gpus.gpu[comp].name);
    }
    set_item(a, ITEM_GPU, GR_STATUS_LEFT, 0, a->has_dev && !a->dev.warp ? GR_C_ACCENT : GR_C_WARN, t);

    widen(gr_simd_name(hw->cpu.simd), w1, GR_COUNT(w1));
    if (hw->cpu.eff_cores > 0)
        swprintf(t, GR_COUNT(t), L"CPU %dP + %dE cores \x00B7 %d threads \x00B7 %ls", hw->cpu.perf_cores, hw->cpu.eff_cores,
                 hw->cpu.logical, w1);
    else
        swprintf(t, GR_COUNT(t), L"CPU %d cores \x00B7 %d threads \x00B7 %ls", hw->cpu.cores, hw->cpu.logical, w1);
    set_item(a, ITEM_CPU, GR_STATUS_LEFT, 2, 0, t);

    swprintf(t, GR_COUNT(t), L"%d workers", gr_jobs_workers());
    set_item(a, ITEM_WORKERS, GR_STATUS_LEFT, 6, 0, t);

    if (hw->media_ready) {
        static const GrCodec order[] = { GR_CODEC_AV1, GR_CODEC_HEVC, GR_CODEC_H264, GR_CODEC_VP9 };
        wchar_t list[96] = L"";
        for (size_t i = 0; i < GR_COUNT(order); ++i)
            if (gr_media_encodes(&hw->media, order[i], -1)) {
                widen(gr_codec_name(order[i]), w1, GR_COUNT(w1));
                if (list[0]) wcscat(list, L" ");
                wcscat(list, w1);
            }
        swprintf(t, GR_COUNT(t), L"HW encode %ls", list[0] ? list : L"none");
    } else {
        t[0] = 0;                              /* not asked for yet: nothing to show */
    }
    set_item(a, ITEM_VIDEO, GR_STATUS_LEFT, 7, 0, t);

    swprintf(t, GR_COUNT(t), L"RAM %.0f GB", (double)hw->sys.ram_total / (1024.0 * 1024.0 * 1024.0));
    set_item(a, ITEM_RAM, GR_STATUS_LEFT, 8, 0, t);

    /* Right side, from the edge inwards */
    if (a->frames) swprintf(t, GR_COUNT(t), L"Frame %.2f ms \x00B7 %.0f%% redrawn", a->cpu_ms_last, a->redrawn_last * 100.0);
    else           swprintf(t, GR_COUNT(t), L"Frame \x2013");
    set_item(a, ITEM_FRAME, GR_STATUS_RIGHT, 1, 0, t);

    int d = gr_display_find(&hw->displays, MonitorFromWindow(a->hwnd, MONITOR_DEFAULTTONEAREST));
    if (d >= 0) {
        const GrDisplay* g = &hw->displays.d[d];
        double hz = g->refresh_hz;
        bool whole = fabs(hz - round(hz)) < 0.005;
        swprintf(t, GR_COUNT(t), whole ? L"%ld \x00D7 %ld \x00B7 %.0f Hz%ls \x00B7 %u%%" : L"%ld \x00D7 %ld \x00B7 %.2f Hz%ls \x00B7 %u%%",
                 (long)(g->rect.right - g->rect.left), (long)(g->rect.bottom - g->rect.top), hz, g->hdr ? L" \x00B7 HDR" : L"",
                 (unsigned)(a->dpi * 100u / 96u));
    } else {
        swprintf(t, GR_COUNT(t), L"Display ?");
    }
    set_item(a, ITEM_DISPLAY, GR_STATUS_RIGHT, 4, 0, t);

    if (!hw->sys.battery)          swprintf(t, GR_COUNT(t), L"Mains power");
    else if (hw->sys.saver)        swprintf(t, GR_COUNT(t), L"Battery saver \x00B7 %d%%", hw->sys.battery_pct);
    else if (hw->sys.on_ac)        swprintf(t, GR_COUNT(t), L"Plugged in \x00B7 %d%%", hw->sys.battery_pct);
    else                           swprintf(t, GR_COUNT(t), L"Battery \x00B7 %d%%", hw->sys.battery_pct);
    set_item(a, ITEM_POWER, GR_STATUS_RIGHT, 5, hw->sys.saver ? GR_C_WARN : 0, t);

    a->status.items = a->items;
    a->status.count = ITEM_COUNT;
}

/* ---- Graphics device ----------------------------------------------------------------------------- */

static int wanted_gpu(App* a) {
    return gr_hw_gpu_for_monitor(&a->hw, MonitorFromWindow(a->hwnd, MONITOR_DEFAULTTONEAREST));
}

static void gpu_down(App* a) {
    if (a->canvas) gr_canvas_unbind(a->canvas);
    gr_swap_destroy(&a->swap);
    if (a->has_dev) gr_device_destroy(&a->dev);
    a->has_dev = false;
    a->frame_token = false;
}

static bool gpu_up(App* a) {
    const int64_t t0 = gr_clock_ticks();
    int g = wanted_gpu(a);
    const LUID* luid = g >= 0 ? &a->hw.gpus.gpu[g].luid : NULL;
    if (!gr_device_create(&a->dev, luid)) { gr_log("Device   none could be made"); return false; }
    a->has_dev = true;
    a->ui_gpu = a->dev.warp ? -1 : gr_gpu_find(&a->hw.gpus, a->dev.luid);
    if (!gr_swap_create(&a->swap, &a->dev, a->hwnd, a->w, a->h) || !gr_canvas_bind(a->canvas, &a->dev)) {
        gr_log("Device   swap chain or canvas failed on %s", gr_utf8(a->dev.name, (char[160]){ 0 }, 160));
        gpu_down(a);
        return false;
    }
    char name[160];
    gr_log("Device   UI on %s (feature level %s%s) in %.1f ms", gr_utf8(a->dev.name, name, sizeof name),
           gr_gpu_level((uint32_t)a->dev.level), a->dev.warp ? ", WARP" : "", gr_clock_ticks_ms(gr_clock_ticks() - t0));
    invalidate_all(a);
    update_status(a);
    return true;
}

/* The window may now be on a screen of another card: draw there, so frames don't cross between cards */
static void follow_gpu(App* a, const char* why) {
    int g = wanted_gpu(a);
    if (a->has_dev && (g < 0 || g == a->ui_gpu)) return;
    gr_log("Device   moving the UI to the card of this screen (%s)", why);
    gpu_down(a);
    gpu_up(a);
}

/* ---- Drawing ------------------------------------------------------------------------------------- */

static void draw_empty_state(App* a, GrUi* ui, GrRectF area) {
    GrCanvas* c = ui->canvas;
    const float size = gr_px(ui, 72.0f);
    GrFont* big = gr_font_get(ui->fonts, GR_FONT_UI, 600, 22.0f * ui->scale);
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, 12.5f * ui->scale);
    const float block = size + gr_px(ui, 22.0f) + gr_px(ui, 26.0f);
    float y = roundf(area.y + (area.h - block) * 0.5f);
    if (area.h < block + gr_px(ui, 20.0f)) return;
    GrAtlasSlot logo;
    if (gr_icon(ui->icons, GR_ICON_LOGO, (int)size, &logo))
        gr_canvas_mask(c, (int)roundf(area.x + (area.w - size) * 0.5f), (int)y, logo, GR_C_ACCENT);
    y += size + gr_px(ui, 34.0f);
    if (big) {
        const wchar_t* s = L"Greedy";
        gr_text(c, big, roundf(area.x + (area.w - gr_font_width(big, s, -1)) * 0.5f), y, s, GR_C_TEXT, 0.0f);
    }
    y += gr_px(ui, 22.0f);
    if (small) {
        const wchar_t* s = L"No project open";
        gr_text(c, small, roundf(area.x + (area.w - gr_font_width(small, s, -1)) * 0.5f), y, s, GR_C_TEXT_FAINT, 0.0f);
    }
    (void)a;
}

static bool acquire_frame(App* a, DWORD timeout_ms) {
    if (a->frame_token || !a->swap.waitable) return true;
    a->frame_token = WaitForSingleObjectEx(a->swap.waitable, timeout_ms, TRUE) == WAIT_OBJECT_0;
    return a->frame_token;
}

static void render(App* a) {
    if (!a->has_dev || a->minimized || !a->swap.sc || a->w <= 0 || a->h <= 0) return;
    const int64_t t0 = gr_clock_ticks();
    float dt = a->animating ? (float)(gr_clock_ticks_ms(t0 - a->last_frame) / 1000.0) : 1.0f / 60.0f;
    dt = GR_CLAMP(dt, 0.0f, 0.05f);
    a->last_frame = t0;

    GrUi ui = { a->canvas, a->fonts, a->icons, scale_of(a), dt, a->active, a->reduced_motion };
    a->title.title = L"Greedy";
    a->title.maximized = gr_frame_maximized(a->hwnd);
    bool moving = false;
    const GrRectI damage = a->damage;
    for (int pass = 0; pass < 2; ++pass) {     /* a second pass only if the atlas had to be emptied */
        gr_canvas_begin(a->canvas, a->w, a->h, damage, GR_C_BG);
        GrCanvas* c = a->canvas;
        gr_titlebar_layout(&a->title, &ui, (float)a->w);
        const float sh = gr_statusbar_height(&ui);
        const GrRectF bar = { 0.0f, 0.0f, (float)a->w, a->title.height };
        const GrRectF work = { 0.0f, a->title.height, (float)a->w, (float)a->h - a->title.height - sh };
        const GrRectF status = { 0.0f, (float)a->h - sh, (float)a->w, sh };
        /* Each part is built only if it is in the damaged area; the canvas drops whatever else is unseen */
        if (gr_canvas_visible(c, bar))    moving = gr_titlebar_draw(&a->title, &ui);
        if (gr_canvas_visible(c, work))   draw_empty_state(a, &ui, work);
        if (gr_canvas_visible(c, status)) gr_statusbar_draw(&a->status, &ui, status);
        if (gr_canvas_end(c, &a->dev)) break;
    }
    /* The buffer being drawn last held the image of two frames ago: it lacks this frame's changes and
       the previous frame's. Only those are copied; the compositor is told only about this frame's. */
    const GrRectI all = { 0, 0, a->w, a->h };
    const GrRectI drawn = gr_recti_empty(damage) || a->full_present ? all : damage;
    const GrRectI copy = a->stale_buffers > 0 ? all : gr_recti_union(drawn, a->prev_damage);
    gr_canvas_copy(a->canvas, &a->dev, a->swap.back, copy);
    const double cpu_ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);

    RECT dirty = { drawn.x0, drawn.y0, drawn.x1, drawn.y1 };
    const bool partial = !a->full_present;
    HRESULT hr = gr_swap_present(&a->swap, partial ? &dirty : NULL, partial ? 1 : 0);
    a->frame_token = false;
    a->full_present = false;
    if (a->stale_buffers > 0) a->stale_buffers--;
    a->prev_damage = drawn;
    a->damage = (GrRectI){ 0, 0, 0, 0 };
    a->animating = moving;
    a->anim_area = moving ? buttons_rect(a) : (GrRectI){ 0, 0, 0, 0 };
    if (moving) invalidate(a, a->anim_area);
    a->redrawn_last = (double)(drawn.x1 - drawn.x0) * (double)(drawn.y1 - drawn.y0) / ((double)a->w * (double)a->h);
    a->redrawn_sum += a->redrawn_last;
    a->frames++;
    a->cpu_ms_last = cpu_ms;
    a->cpu_ms_sum += cpu_ms;
    if (cpu_ms > a->cpu_ms_max) a->cpu_ms_max = cpu_ms;
    if (a->frames == 1)
        gr_log("Frame    first one %.2f ms of CPU, %llu shapes; %.1f ms after the process started",
               cpu_ms, (unsigned long long)gr_canvas_shapes(a->canvas), gr_clock_process_ms());
    update_status(a);                          /* shown on the next frame: no extra frame just for it */

    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || gr_device_lost(&a->dev)) {
        gr_log("Device   lost (0x%08lX): making it again", (unsigned long)hr);
        gpu_down(a);
        gpu_up(a);
    } else if (a->swap.occluded && !a->occluded) {
        a->occluded = true;                    /* nothing to see: stop drawing, look again now and then */
        SetTimer(a->hwnd, TIMER_OCCLUDED, 500, NULL);
    }
}

/* Draws now, inside the message (resizing, painting): the window never shows stale content */
static void render_now(App* a) {
    if (gr_recti_empty(a->damage)) invalidate_all(a);
    acquire_frame(a, 40);
    render(a);
}

static bool wants_frame(const App* a) {
    return a->has_dev && !a->minimized && !a->occluded && !gr_recti_empty(a->damage);
}

/* ---- Title bar input ----------------------------------------------------------------------------- */

static GrTitleHit hit_of_ht(LRESULT ht) {
    switch (ht) {
        case HTMINBUTTON: return GR_TITLE_MIN;
        case HTMAXBUTTON: return GR_TITLE_MAX;
        case HTCLOSE:     return GR_TITLE_CLOSE;
        default:          return GR_TITLE_NONE;
    }
}

static void set_hover(App* a, GrTitleHit h) {
    if (a->title.hover == h) return;
    a->title.hover = h;
    invalidate(a, buttons_rect(a));
    a->animating = true;
}

static LRESULT hit_test(App* a, LPARAM lp) {
    LRESULT def = DefWindowProcW(a->hwnd, WM_NCHITTEST, 0, lp);     /* the invisible borders */
    if (def != HTCLIENT) return def;
    POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
    ScreenToClient(a->hwnd, &pt);
    LRESULT edge = gr_frame_edge(a->hwnd, pt, a->dpi);
    if (edge != HTNOWHERE) return edge;
    switch (gr_titlebar_hit(&a->title, (float)pt.x, (float)pt.y)) {
        case GR_TITLE_MIN:     return HTMINBUTTON;
        case GR_TITLE_MAX:     return HTMAXBUTTON;    /* Windows 11 shows the snap layouts here */
        case GR_TITLE_CLOSE:   return HTCLOSE;
        case GR_TITLE_MENU:    return HTSYSMENU;
        case GR_TITLE_CAPTION: return HTCAPTION;
        default:               return HTCLIENT;
    }
}

/* ---- Window procedure ---------------------------------------------------------------------------- */

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    App* a = &g_app;
    switch (msg) {
        case WM_NCCALCSIZE:
            return gr_frame_calcsize(h, wp, lp);

        case WM_NCHITTEST:
            return hit_test(a, lp);

        case WM_NCACTIVATE:
            a->active = wp != 0;
            invalidate(a, titlebar_rect(a));
            invalidate(a, statusbar_rect(a));
            return DefWindowProcW(h, msg, wp, -1);     /* -1: Windows must not paint a caption */

        case WM_NCMOUSEMOVE: {
            if (!a->nc_tracking) {
                TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE | TME_NONCLIENT, h, 0 };
                a->nc_tracking = TrackMouseEvent(&tme) != 0;
            }
            GrTitleHit b = hit_of_ht((LRESULT)wp);
            set_hover(a, b);
            if (b != GR_TITLE_NONE) return 0;
            break;
        }
        case WM_NCMOUSELEAVE:
            a->nc_tracking = false;
            a->title.press = GR_TITLE_NONE;
            set_hover(a, GR_TITLE_NONE);
            invalidate(a, buttons_rect(a));
            return 0;

        case WM_MOUSEMOVE:
            set_hover(a, GR_TITLE_NONE);
            break;

        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK: {
            GrTitleHit b = hit_of_ht((LRESULT)wp);
            if (b != GR_TITLE_NONE) {
                a->title.press = b;
                invalidate(a, buttons_rect(a));
                return 0;
            }
            if (wp == HTSYSMENU && msg == WM_NCLBUTTONDOWN) {
                POINT p = { 0, (LONG)a->title.height };
                ClientToScreen(h, &p);
                gr_frame_menu(h, p.x, p.y);
                return 0;
            }
            if (wp == HTSYSMENU) { PostMessageW(h, WM_SYSCOMMAND, SC_CLOSE, 0); return 0; }  /* double click, as ever */
            break;
        }
        case WM_NCLBUTTONUP: {
            GrTitleHit b = hit_of_ht((LRESULT)wp);
            GrTitleHit pressed = a->title.press;
            a->title.press = GR_TITLE_NONE;
            invalidate(a, buttons_rect(a));
            if (b != GR_TITLE_NONE) {
                if (b == pressed) {
                    WPARAM cmd = b == GR_TITLE_MIN ? SC_MINIMIZE : b == GR_TITLE_CLOSE ? SC_CLOSE
                               : gr_frame_maximized(h) ? SC_RESTORE : SC_MAXIMIZE;
                    PostMessageW(h, WM_SYSCOMMAND, cmd, 0);
                }
                return 0;
            }
            break;
        }
        case WM_NCRBUTTONUP:
            if (wp == HTCAPTION || wp == HTSYSMENU) { gr_frame_menu(h, (short)LOWORD(lp), (short)HIWORD(lp)); return 0; }
            break;

        case WM_LBUTTONUP:
            if (a->title.press != GR_TITLE_NONE) { a->title.press = GR_TITLE_NONE; invalidate(a, buttons_rect(a)); }
            break;

        case WM_SIZE:
            a->minimized = wp == SIZE_MINIMIZED;
            if (a->minimized) return 0;
            a->w = LOWORD(lp);
            a->h = HIWORD(lp);
            a->occluded = false;
            if (a->has_dev && !gr_swap_resize(&a->swap, &a->dev, a->w, a->h)) {
                gr_log("Swap     resize to %dx%d failed: making the device again", a->w, a->h);
                gpu_down(a);
                gpu_up(a);
            }
            a->frame_token = false;           /* a new buffer set: wait for it again */
            invalidate_all(a);
            if (a->shown) render_now(a);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            EndPaint(h, &ps);
            if (a->shown) { invalidate_all(a); render_now(a); }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;

        case WM_ACTIVATE:
            a->occluded = false;
            break;

        case WM_TIMER:
            if (wp == TIMER_OCCLUDED) {
                KillTimer(h, TIMER_OCCLUDED);
                a->occluded = false;
                invalidate_all(a);
                return 0;
            }
            break;

        case WM_GETMINMAXINFO: {
            MINMAXINFO* mm = (MINMAXINFO*)lp;
            const UINT dpi = a->dpi ? a->dpi : GetDpiForWindow(h);
            const int b = gr_frame_border(dpi);
            mm->ptMinTrackSize.x = MulDiv(MIN_W_DIP, (int)dpi, 96) + 2 * b;
            mm->ptMinTrackSize.y = MulDiv(MIN_H_DIP, (int)dpi, 96) + b;
            return 0;
        }
        case WM_DPICHANGED: {
            a->dpi = HIWORD(wp);
            const RECT* r = (const RECT*)lp;
            SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            gr_log("Window   scale %u%%", (unsigned)(a->dpi * 100u / 96u));
            follow_gpu(a, "scale changed");
            update_status(a);
            invalidate_all(a);
            return 0;
        }
        case WM_EXITSIZEMOVE:
            follow_gpu(a, "moved");
            update_status(a);
            invalidate(a, statusbar_rect(a));
            return 0;

        case WM_DISPLAYCHANGE:
            gr_hw_refresh_displays(&a->hw);
            follow_gpu(a, "screens changed");
            update_status(a);
            invalidate_all(a);
            a->occluded = false;
            return 0;

        case WM_SETTINGCHANGE:
            read_motion(a);
            break;

        case WM_POWERBROADCAST:
            if (wp == PBT_POWERSETTINGCHANGE || wp == PBT_APMPOWERSTATUSCHANGE) {
                gr_hw_refresh_power(&a->hw);
                read_motion(a);
                update_status(a);
                invalidate(a, statusbar_rect(a));
            }
            return TRUE;

        case WM_GR_MEDIA:
            gr_hw_take_media(&a->hw, lp);
            gr_hw_log_media(&a->hw);
            update_status(a);
            invalidate(a, statusbar_rect(a));
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---- Start, loop, end ---------------------------------------------------------------------------- */

static HWND make_window(HINSTANCE inst) {
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = L"GreedyMain";
    if (!RegisterClassExW(&wc)) return NULL;

    /* On the screen the mouse is on, 1280 × 800 DIPs or 90% of it, centred */
    POINT cur;
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof mi, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, 0 };
    GetMonitorInfoW(mon, &mi);
    UINT dpi = GetDpiForSystem();
    int d = gr_display_find(&g_app.hw.displays, mon);
    if (d >= 0) dpi = g_app.hw.displays.d[d].dpi;
    const int ww = mi.rcWork.right - mi.rcWork.left, wh = mi.rcWork.bottom - mi.rcWork.top;
    int w = GR_MIN(MulDiv(1280, (int)dpi, 96), ww * 9 / 10);
    int h = GR_MIN(MulDiv(800, (int)dpi, 96), wh * 9 / 10);
    int x = mi.rcWork.left + (ww - w) / 2, y = mi.rcWork.top + (wh - h) / 2;
    gr_frame_outer(dpi, &x, &y, &w, &h);
    return CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"Greedy",
                           WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h, NULL, NULL, inst, NULL);
}

int gr_app_run(HINSTANCE inst, int show) {
    App* a = &g_app;
    memset(a, 0, sizeof *a);
    a->active = true;
    a->ui_gpu = -1;

    gr_hw_detect(&a->hw);
    gr_hw_log(&a->hw);
    gr_jobs_start(gr_hw_workers(&a->hw));
    read_motion(a);
    gr_frame_dark_menus();

    a->canvas = gr_canvas_create();
    if (!a->canvas) { MessageBoxW(NULL, L"The graphics shaders could not be prepared.", L"Greedy", MB_ICONERROR); return 1; }
    a->fonts = gr_fonts_create(gr_canvas_atlas(a->canvas));
    a->icons = gr_icons_create(gr_canvas_atlas(a->canvas));

    a->hwnd = make_window(inst);
    if (!a->hwnd) { gr_log("Window   could not be made (%lu)", GetLastError()); return 1; }
    a->dpi = GetDpiForWindow(a->hwnd);
    gr_frame_style(a->hwnd);
    SetWindowPos(a->hwnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT rc;
    GetClientRect(a->hwnd, &rc);
    a->w = rc.right;
    a->h = rc.bottom;
    gpu_up(a);
    a->power[0] = RegisterPowerSettingNotification(a->hwnd, &kAcDc, DEVICE_NOTIFY_WINDOW_HANDLE);
    a->power[1] = RegisterPowerSettingNotification(a->hwnd, &kSaver, DEVICE_NOTIFY_WINDOW_HANDLE);
    a->power[2] = RegisterPowerSettingNotification(a->hwnd, &kBatt, DEVICE_NOTIFY_WINDOW_HANDLE);

    /* Shown hidden from the compositor until the first frame is drawn: no white or empty flash */
    gr_frame_set_cloaked(a->hwnd, true);
    ShowWindow(a->hwnd, show);
    a->shown = true;
    render_now(a);
    gr_frame_set_cloaked(a->hwnd, false);
    gr_log("Window   on screen %.1f ms after the process started", gr_clock_process_ms());

    MSG m;
    for (;;) {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) goto done;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (wants_frame(a)) {
            /* Wait for the swap chain to take a frame (the screen's pace), or for a message */
            if (a->frame_token || !a->swap.waitable) { render(a); continue; }
            DWORD r = MsgWaitForMultipleObjectsEx(1, &a->swap.waitable, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE | MWMO_ALERTABLE);
            if (r == WAIT_OBJECT_0) { a->frame_token = true; render(a); }
        } else {
            MsgWaitForMultipleObjectsEx(0, NULL, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE | MWMO_ALERTABLE);
        }
    }
done:
    if (a->frames)
        gr_log("Frames   %llu drawn, CPU %.3f ms on average, %.3f ms at most; %.1f%% of the window redrawn on average",
               (unsigned long long)a->frames, a->cpu_ms_sum / (double)a->frames, a->cpu_ms_max, a->redrawn_sum * 100.0 / (double)a->frames);
    for (int i = 0; i < 3; ++i) if (a->power[i]) UnregisterPowerSettingNotification(a->power[i]);
    gr_jobs_stop();
    gpu_down(a);
    gr_icons_destroy(a->icons);
    gr_fonts_destroy(a->fonts);
    gr_canvas_destroy(a->canvas);
    gr_hw_free(&a->hw);
    return (int)m.wParam;
}
