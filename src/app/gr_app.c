#include "app/gr_app.h"
#include "app/gr_frame.h"
#include "base/gr_clock.h"
#include "base/gr_jobs.h"
#include "base/gr_log.h"
#include "base/gr_path.h"
#include "gfx/gr_canvas.h"
#include "gfx/gr_swapchain.h"
#include "hw/gr_hw.h"
#include "ui/gr_dock.h"
#include "ui/gr_menu.h"
#include "ui/gr_perfmon.h"
#include "ui/gr_statusbar.h"
#include "ui/gr_titlebar.h"
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define WM_GR_MEDIA      (WM_APP + 1)
#define WM_GR_PERF       (WM_APP + 2)
#define PERF_INTERVAL_MS 1000
#define TIMER_OCCLUDED   1
#define MIN_W_DIP        640
#define MIN_H_DIP        400

static const GUID kAcDc  = { 0x5d3e9a59, 0xe9d5, 0x4b00, { 0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48 } };
static const GUID kSaver = { 0xe00958c0, 0xc213, 0x4ace, { 0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5 } };
static const GUID kBatt  = { 0xa7ad8041, 0xb45a, 0x4cae, { 0x87, 0xa3, 0xee, 0xcb, 0xb4, 0x68, 0xa9, 0xe1 } };

/* ---- Commands and menus -------------------------------------------------------------------------- */

enum {
    CMD_EXIT = 1,
    CMD_STATUSBAR,
    CMD_PERFMON,
    CMD_LOG,
    CMD_WEBSITE,
};

static const GrMenuItem kFile[]   = { { L"Exit", L"Alt+F4", CMD_EXIT } };
static const GrMenuItem kView[]   = { { L"Status Bar", NULL, CMD_STATUSBAR } };
static const GrMenuItem kWindow[] = { { L"Performance Monitor", L"Ctrl+Shift+M", CMD_PERFMON } };
static const GrMenuItem kHelp[]   = { { L"Open Log File", NULL, CMD_LOG }, { NULL, NULL, 0 }, { L"Greedy on GitHub", NULL, CMD_WEBSITE } };
static const GrMenu kMenus[] = {
    { L"File",   L'f', kFile,   (int)GR_COUNT(kFile) },
    { L"View",   L'v', kView,   (int)GR_COUNT(kView) },
    { L"Window", L'w', kWindow, (int)GR_COUNT(kWindow) },
    { L"Help",   L'h', kHelp,   (int)GR_COUNT(kHelp) },
};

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
    bool          status_visible;
    GrMenuBar     menubar;
    GrDock        dock;
    bool          perf_open;
    GrPerf*       perf;
    GrPerfView    perf_view;
    GrRectF       work_r, status_r, dock_area;   /* layout, pixels */
    bool          mouse_tracking;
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
    /* What the status bar and the monitor show: the last frame that drew more than the status bar.
       A frame that only refreshes these numbers doesn't replace them, so showing them never loops. */
    double        shown_ms, shown_redrawn;
    size_t        shown_shapes, shown_culled;
    int64_t       shown_at;
} App;

static App g_app;

static bool menu_state(void* ctx, int cmd, bool* checked) {
    const App* a = (const App*)ctx;
    *checked = (cmd == CMD_STATUSBAR && a->status_visible) || (cmd == CMD_PERFMON && a->perf_open);
    return true;
}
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
    if (!a->status_visible) return (GrRectI){ 0, 0, 0, 0 };
    int h = (int)ceilf(GR_STATUSBAR_DIP * scale_of(a)) + 1;
    return (GrRectI){ 0, a->h - h, a->w, a->h };
}

static GrUi ui_of(App* a, float dt) {
    GrUi ui = { a->canvas, a->fonts, a->icons, scale_of(a), dt, a->active, a->reduced_motion };
    return ui;
}

/* Where everything goes: title bar, menus, work area, docked panel, status bar */
static void layout(App* a, const GrUi* ui) {
    gr_titlebar_layout(&a->title, ui, (float)a->w);
    gr_menubar_layout(&a->menubar, ui, a->title.menu_w - gr_px(ui, 4.0f), 0.0f, a->title.height);
    a->title.text_x0 = a->menubar.end;
    const float sh = a->status_visible ? gr_statusbar_height(ui) : 0.0f;
    a->status_r = (GrRectF){ 0.0f, (float)a->h - sh, (float)a->w, sh };
    a->dock_area = (GrRectF){ 0.0f, a->title.height, (float)a->w, fmaxf(0.0f, (float)a->h - a->title.height - sh) };
    a->work_r = a->dock_area;
    if (a->perf_open) {
        gr_dock_layout(&a->dock, ui, a->dock_area);
        a->work_r.w = a->dock.rect.x - a->dock_area.x;
    }
}

static void relayout(App* a) {
    GrUi ui = ui_of(a, 0.0f);
    layout(a, &ui);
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
    if (a->frames) swprintf(t, GR_COUNT(t), a->shown_redrawn < 0.095 ? L"Frame %.2f ms \x00B7 %.1f%% redrawn" : L"Frame %.2f ms \x00B7 %.0f%% redrawn",
                            a->shown_ms, a->shown_redrawn * 100.0);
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

    GrUi ui = ui_of(a, dt);
    a->title.title = L"Greedy";
    a->title.maximized = gr_frame_maximized(a->hwnd);
    bool moving = false;
    const GrRectI damage = a->damage;
    GrPerfmonExtra extra = { a->shown_ms, a->shown_redrawn, a->shown_shapes, a->shown_culled,
                             gr_jobs_workers(), gr_jobs_busy(), gr_jobs_pending(), a->ui_gpu, gr_hw_gpu_for_compute(&a->hw) };
    for (int pass = 0; pass < 2; ++pass) {     /* a second pass only if the atlas had to be emptied */
        /* The damaged area starts as the work area's background, so the work area needs no fill of its own */
        gr_canvas_begin(a->canvas, a->w, a->h, damage, GR_C_BG);
        GrCanvas* c = a->canvas;
        layout(a, &ui);
        const GrRectF bar = { 0.0f, 0.0f, (float)a->w, a->title.height };
        /* Each part is built only if it reaches the damaged area; the canvas drops whatever else is unseen */
        if (gr_canvas_visible(c, bar)) {
            moving = gr_titlebar_draw(&a->title, &ui);
            gr_menubar_draw(&a->menubar, &ui);
        }
        if (gr_canvas_visible(c, a->work_r)) {
            gr_canvas_clip(c, gr_recti_of(a->work_r));
            draw_empty_state(a, &ui, a->work_r);
            gr_canvas_clip(c, (GrRectI){ 0, 0, 0, 0 });
        }
        if (a->perf_open && gr_canvas_visible(c, a->dock.rect)) {
            gr_dock_draw(&a->dock, &ui, L"Performance Monitor");
            if (gr_canvas_visible(c, a->dock.body)) {
                gr_canvas_clip(c, gr_recti_of(a->dock.body));
                a->dock.content_h = gr_perfmon_draw(&ui, a->dock.body, a->dock.scroll, &a->perf_view, &a->hw.gpus, &extra);
                gr_dock_draw_scrollbar(&a->dock, &ui);
                gr_canvas_clip(c, (GrRectI){ 0, 0, 0, 0 });
            }
        }
        if (a->status_visible && gr_canvas_visible(c, a->status_r)) gr_statusbar_draw(&a->status, &ui, a->status_r);
        gr_menu_draw(&a->menubar, &ui, menu_state, a);
        if (gr_canvas_end(c, &a->dev)) break;
    }    /* The buffer being drawn last held the image of two frames ago: it lacks this frame's changes and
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
    /* Show this frame's numbers, unless all it did was show the last ones. While something animates
       they are refreshed four times a second at most; when it stops, once more with the final frame. */
    const GrRectI bar = statusbar_rect(a);
    const bool numbers_only = a->status_visible && !gr_recti_empty(damage) && drawn.x0 >= bar.x0 && drawn.y0 >= bar.y0 &&
                              drawn.x1 <= bar.x1 && drawn.y1 <= bar.y1;
    if (!numbers_only) {
        a->shown_ms = cpu_ms;
        a->shown_redrawn = a->redrawn_last;
        a->shown_shapes = gr_canvas_shapes(a->canvas);
        a->shown_culled = gr_canvas_culled(a->canvas);
        update_status(a);
        if (a->status_visible && (!moving || gr_clock_ticks_ms(t0 - a->shown_at) >= 250.0)) {
            a->shown_at = t0;
            invalidate(a, bar);
        }
    }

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
    /* The menu titles take clicks; with a menu open, so does the rest of the bar (a click there closes it) */
    const GrTitleHit th = gr_titlebar_hit(&a->title, (float)pt.x, (float)pt.y);
    if (gr_menubar_hit(&a->menubar, (float)pt.x, (float)pt.y) >= 0) return HTCLIENT;
    if (a->menubar.open >= 0 && (th == GR_TITLE_CAPTION || th == GR_TITLE_MENU)) return HTCLIENT;
    switch (th) {
        case GR_TITLE_MIN:     return HTMINBUTTON;
        case GR_TITLE_MAX:     return HTMAXBUTTON;    /* Windows 11 shows the snap layouts here */
        case GR_TITLE_CLOSE:   return HTCLOSE;
        case GR_TITLE_MENU:    return HTSYSMENU;
        case GR_TITLE_CAPTION: return HTCAPTION;
        default:               return HTCLIENT;
    }
}

/* ---- Commands, menus and panels ------------------------------------------------------------------ */

static void set_perf(App* a, bool open) {
    if (open == a->perf_open) return;
    a->perf_open = open;
    if (open) {
        /* The sampler exists only while the panel is open: closed, it costs nothing */
        a->perf = gr_perf_start(&a->hw.gpus, a->hwnd, WM_GR_PERF, PERF_INTERVAL_MS);
        a->dock.scroll = 0.0f;
    } else {
        gr_perf_stop(a->perf);
        a->perf = NULL;
        gr_perf_view_free(&a->perf_view);
        a->dock.hover = GR_DOCK_NONE;
        a->dock.dragging = false;
        a->dock.close_press = false;
    }
    relayout(a);
    invalidate_all(a);
}

static void run_command(App* a, int cmd) {
    switch (cmd) {
        case CMD_EXIT:      PostMessageW(a->hwnd, WM_CLOSE, 0, 0); break;
        case CMD_STATUSBAR: a->status_visible = !a->status_visible; relayout(a); invalidate_all(a); break;
        case CMD_PERFMON:   set_perf(a, !a->perf_open); break;
        case CMD_LOG: {
            wchar_t path[MAX_PATH * 2];
            swprintf(path, GR_COUNT(path), L"%lsgreedy.log", gr_exe_dir());
            ShellExecuteW(a->hwnd, L"open", path, NULL, NULL, SW_SHOWNORMAL);
            break;
        }
        case CMD_WEBSITE:
            ShellExecuteW(a->hwnd, L"open", L"https://github.com/alvin-wrn/greedy", NULL, NULL, SW_SHOWNORMAL);
            break;
        default: break;
    }
}

static void invalidate_menus(App* a) {
    GrUi ui = ui_of(a, 0.0f);
    invalidate(a, gr_recti_of(gr_menubar_rect(&a->menubar)));
    invalidate(a, gr_recti_of(gr_menu_damage(&a->menubar, &ui)));
}

static void open_menu(App* a, int index, bool keyboard) {
    GrUi ui = ui_of(a, 0.0f);
    layout(a, &ui);
    invalidate_menus(a);                       /* where the old one was */
    if (index < 0) {
        gr_menu_close(&a->menubar);
        /* The title under the mouse now, not the one it was over when the menu opened */
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(a->hwnd, &p);
        a->menubar.hover = gr_menubar_hit(&a->menubar, (float)p.x, (float)p.y);
    } else {
        gr_menu_open(&a->menubar, &ui, index, keyboard, menu_state, a);
    }
    invalidate_menus(a);                       /* where the new one is */
}

/* The parts of the panel that change with the mouse: header, edge and scroll bar, not the content */
static void invalidate_dock_chrome(App* a) {
    if (!a->perf_open) return;
    const float s = scale_of(a);
    invalidate(a, gr_recti_of(a->dock.header));
    invalidate(a, gr_recti_of(a->dock.splitter));
    invalidate(a, gr_recti_of((GrRectF){ a->dock.rect.x + a->dock.rect.w - 12.0f * s, a->dock.body.y, 12.0f * s, a->dock.body.h }));
}

static void on_mouse_move(App* a, float x, float y) {
    relayout(a);
    if (!a->mouse_tracking) {
        TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, a->hwnd, 0 };
        a->mouse_tracking = TrackMouseEvent(&tme) != 0;
    }
    if (a->dock.dragging) {
        GrUi ui = ui_of(a, 0.0f);
        gr_dock_drag(&a->dock, &ui, x, a->dock_area);
        layout(a, &ui);
        invalidate(a, gr_recti_of(a->dock_area));     /* the work area and the panel both change */
        return;
    }
    GrMenuBar* m = &a->menubar;
    const int title = gr_menubar_hit(m, x, y);
    if (m->open >= 0) {
        if (title >= 0 && title != m->open) { open_menu(a, title, false); return; }
        const int hot = gr_menu_hit(m, x, y);
        if (hot != m->hot && (hot >= 0 || !m->keyboard)) {
            m->hot = hot;
            m->keyboard = false;
            invalidate_menus(a);
        }
        return;
    }
    if (title != m->hover) { m->hover = title; invalidate(a, gr_recti_of(gr_menubar_rect(m))); }
    if (a->perf_open) {
        const GrDockHit h = gr_dock_hit(&a->dock, x, y);
        if (h != a->dock.hover) { a->dock.hover = h; invalidate_dock_chrome(a); }
    }
}

static void on_mouse_leave(App* a) {
    a->mouse_tracking = false;
    if (a->menubar.hover >= 0) { a->menubar.hover = -1; invalidate(a, gr_recti_of(gr_menubar_rect(&a->menubar))); }
    if (a->menubar.open >= 0 && !a->menubar.keyboard && a->menubar.hot >= 0) { a->menubar.hot = -1; invalidate_menus(a); }
    if (a->perf_open && a->dock.hover != GR_DOCK_NONE && !a->dock.dragging) { a->dock.hover = GR_DOCK_NONE; invalidate_dock_chrome(a); }
}

static void on_mouse_down(App* a, float x, float y) {
    relayout(a);
    GrMenuBar* m = &a->menubar;
    const int title = gr_menubar_hit(m, x, y);
    if (m->open >= 0) {
        if (gr_menu_hit(m, x, y) >= 0) return;                  /* chosen when the button comes up */
        if (gr_rectf_has(m->drop, x, y)) return;                /* a separator or the padding */
        open_menu(a, title == m->open ? -1 : title, false);      /* elsewhere: close, or switch menus */
        return;                                                  /* the click only closes the menu */
    }
    if (title >= 0) { open_menu(a, title, false); return; }
    if (a->perf_open) {
        switch (gr_dock_hit(&a->dock, x, y)) {
            case GR_DOCK_CLOSE:
                a->dock.close_press = true;
                invalidate_dock_chrome(a);
                break;
            case GR_DOCK_SPLITTER:
                a->dock.dragging = true;
                a->dock.drag_offset = x - a->dock.rect.x;
                SetCapture(a->hwnd);
                invalidate_dock_chrome(a);
                break;
            default: break;
        }
    }
}

static void on_mouse_up(App* a, float x, float y) {
    relayout(a);
    GrMenuBar* m = &a->menubar;
    if (m->open >= 0) {
        const int it = gr_menu_hit(m, x, y);
        if (it >= 0) {
            bool chk;
            const int cmd = m->menus[m->open].items[it].cmd;
            const bool on = menu_state(a, cmd, &chk);
            open_menu(a, -1, false);
            if (on) run_command(a, cmd);
        }
        return;
    }
    if (a->dock.dragging) {
        a->dock.dragging = false;
        ReleaseCapture();
        invalidate_dock_chrome(a);
    }
    if (a->dock.close_press) {
        a->dock.close_press = false;
        if (gr_dock_hit(&a->dock, x, y) == GR_DOCK_CLOSE) set_perf(a, false);
        else invalidate_dock_chrome(a);
    }
}

static void on_wheel(App* a, POINT screen, int delta) {
    if (!a->perf_open) return;
    ScreenToClient(a->hwnd, &screen);
    relayout(a);
    if (!gr_rectf_has(a->dock.body, (float)screen.x, (float)screen.y)) return;
    if (gr_dock_scroll(&a->dock, -(float)delta / (float)WHEEL_DELTA * 48.0f * scale_of(a)))
        invalidate(a, gr_recti_of(a->dock.body));               /* only the panel's content moves */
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
            on_mouse_move(a, (float)(short)LOWORD(lp), (float)(short)HIWORD(lp));
            return 0;

        case WM_MOUSELEAVE:
            on_mouse_leave(a);
            return 0;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            on_mouse_down(a, (float)(short)LOWORD(lp), (float)(short)HIWORD(lp));
            return 0;

        case WM_MOUSEWHEEL: {
            POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
            on_wheel(a, p, GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && a->perf_open) {
                POINT p;
                GetCursorPos(&p);
                ScreenToClient(h, &p);
                if (a->dock.dragging || gr_dock_hit(&a->dock, (float)p.x, (float)p.y) == GR_DOCK_SPLITTER) {
                    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE));
                    return TRUE;
                }
            }
            break;

        case WM_CAPTURECHANGED:
            if (a->dock.dragging && (HWND)lp != h) { a->dock.dragging = false; invalidate_dock_chrome(a); }
            break;

        case WM_KEYDOWN: {
            const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
            if (a->menubar.open >= 0) {
                GrUi ui = ui_of(a, 0.0f);
                invalidate_menus(a);
                const int cmd = gr_menu_key(&a->menubar, &ui, (UINT)wp, menu_state, a);
                invalidate_menus(a);
                if (cmd) run_command(a, cmd);
                return 0;
            }
            if (ctrl && shift && wp == 'M') { run_command(a, CMD_PERFMON); return 0; }
            break;
        }
        case WM_SYSCOMMAND:
            /* Alt, F10 or Alt+letter: Greedy's own menus; Alt+Space stays the window menu */
            if ((wp & 0xFFF0) == SC_KEYMENU && lp != ' ') {
                if (a->menubar.open >= 0) { open_menu(a, -1, false); return 0; }
                const int i = lp ? gr_menu_find(&a->menubar, (wchar_t)lp) : 0;
                if (i >= 0) open_menu(a, i, true);
                return 0;
            }
            break;

        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK: {
            if (a->menubar.open >= 0) open_menu(a, -1, false);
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
            on_mouse_up(a, (float)(short)LOWORD(lp), (float)(short)HIWORD(lp));
            return 0;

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
            if (LOWORD(wp) == WA_INACTIVE && a->menubar.open >= 0) open_menu(a, -1, false);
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

        case WM_GR_PERF:
            /* A new sample: only the panel's content is drawn again */
            if (a->perf_open && gr_perf_read(a->perf, &a->perf_view)) invalidate(a, gr_recti_of(a->dock.body));
            return 0;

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
    a->status_visible = true;
    gr_menubar_init(&a->menubar, kMenus, (int)GR_COUNT(kMenus));
    gr_dock_init(&a->dock);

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
    set_perf(a, false);
    gr_jobs_stop();
    gpu_down(a);
    gr_icons_destroy(a->icons);
    gr_fonts_destroy(a->fonts);
    gr_canvas_destroy(a->canvas);
    gr_menubar_free(&a->menubar);
    gr_hw_free(&a->hw);
    return (int)m.wParam;
}
