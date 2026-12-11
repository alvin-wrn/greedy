#include "app/gr_app.h"
#include "app/gr_frame.h"
#include "app/gr_pace.h"
#include "app/gr_hang.h"
#include "base/gr_writer.h"
#include "app/gr_framestat.h"
#include "app/gr_workspace.h"
#include "base/gr_budget.h"
#include "base/gr_clock.h"
#include "base/gr_cmd.h"
#include "base/gr_cpuacct.h"
#include "base/gr_events.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_jobs.h"
#include "base/gr_log.h"
#include "base/gr_mclock.h"
#include "base/gr_path.h"
#include "base/gr_res.h"
#include "base/gr_settings.h"
#include "gfx/gr_canvas.h"
#include "gfx/gr_swapchain.h"
#include "gfx/gr_gradepass.h"
#include "hw/gr_hw.h"
#include "io/gr_devices.h"
#include "asio/gr_buses.h"
#include "ui/gr_io_panel.h"
#include "ui/gr_media_panel.h"
#include "ui/gr_preview_panel.h"
#include "ui/gr_composer_panel.h"
#include "ui/gr_tasks_panel.h"
#include "ui/gr_names_panel.h"
#include "ui/gr_mixer_panel.h"
#include "scene/gr_pictures.h"
#include "scene/gr_sound.h"
#include "ui/gr_audioproc_panel.h"
#include "scene/gr_studio.h"
#include "ui/gr_props_panel.h"
#include "base/gr_select.h"
#include "media/gr_preview.h"
#include "ui/gr_menu.h"
#include "ui/gr_tooltip.h"
#include "ui/gr_perfmon_panel.h"
#include "ui/gr_dnd.h"
#include "engine/gr_signals.h"
#include "ui/gr_proc_panel.h"
#include "ui/gr_statusbar.h"
#include "ui/gr_titlebar.h"
#include "ui/gr_scenedraw.h"
#include "gfx/gr_design.h"
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define WM_GR_MEDIA      (WM_APP + 1)
#define WM_GR_EVENTS     (WM_APP + 2)
#define WM_GR_SIGNAL     (WM_APP + 60)
#define TIMER_OCCLUDED   1
#define TIMER_SAVE       2
#define TIMER_STATS      4                  /* GREEDY_FRAMESTATS=1: a line of numbers a second */
#define TIMER_WATCH      5                  /* the watchdog: nothing waits forever for a lost message */
#define TIMER_STUDIO     3                  /* transitions and tasks: every frame while one runs, else four times a second */
#define SAVE_DELAY_MS    1500
#define MIN_W_DIP        640
#define MIN_H_DIP        400

static const GUID kAcDc  = { 0x5d3e9a59, 0xe9d5, 0x4b00, { 0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48 } };
static const GUID kSaver = { 0xe00958c0, 0xc213, 0x4ace, { 0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5 } };
static const GUID kBatt  = { 0xa7ad8041, 0xb45a, 0x4cae, { 0x87, 0xa3, 0xee, 0xcb, 0xb4, 0x68, 0xa9, 0xe1 } };

enum { ITEM_FAULT, ITEM_GPU, ITEM_CPU, ITEM_WORKERS, ITEM_VIDEO, ITEM_RAM, ITEM_FRAME, ITEM_DISPLAY, ITEM_POWER, ITEM_COUNT };

/* The menus name commands; what each shows (label, keys, check) comes from the command itself */
typedef struct MenuDef { const wchar_t* title; wchar_t mnemonic; const char* cmds[12]; } MenuDef;
static const MenuDef kMenuDefs[] = {
    { L"File",   L'f', { "app.exit" } },
    { L"Edit",   L'e', { "edit.undo", "edit.redo", "-", "edit.cut", "edit.copy", "edit.paste", "edit.duplicate", "edit.rename", "edit.delete", "-", "edit.all" } },
    { L"View",   L'v', { "view.statusbar" } },
    { L"Window", L'w', { "window.io_browser", "window.media_browser", "window.preview", "window.composer", "window.tasks", "window.names", "window.audioproc", "window.mixer", "window.properties", "-", "window.perfmon" } },
    { L"Help",   L'h', { "help.log", "help.incidents", "-", "help.website" } },
};

typedef struct App {
    HWND          hwnd;
    GrHw          hw;
    GrDevice      dev;
    bool          has_dev;
    int           ui_gpu;
    GrSwap        swap;
    bool          frame_token;          /* the swap chain's waitable was taken and not yet used */
    GrPace        pace;                 /* tells when the next frame may be drawn, inside any loop */
    bool          draw_posted;          /* WM_GR_DRAW is on its way */
    int64_t       damage_since;         /* ticks: when what waits to be drawn first came (0: nothing) */
    bool          healed;               /* the watchdog stepped in for this wait (logged once) */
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
    GrMenu        menus[GR_COUNT(kMenuDefs)];
    GrMenuItem    menu_items[GR_COUNT(kMenuDefs)][12];
    GrWorkspace   ws;
    GrPanel*      perf_panel;
    GrPanel*      io_panel;
    UINT          show_bus_msg;            /* a bus driver's control panel asking for its bus */
    GrPanel*      media_panel;
    GrPanel*      preview_panel;
    GrPanel*      props_panel;
    GrPanel*      composer_panel;
    GrPanel*      tasks_panel;
    GrPanel*      names_panel;
    GrPanel*      mixer_panel;
    GrPanel*      audioproc_panel;
    GrPanel*      proc_panel;              /* Processors */
    bool          studio_fast;             /* TIMER_STUDIO at frame rate */
    uint32_t      sel_shown;               /* the last selection that brought Properties up */
    GrRectF       work_r, status_r, dock_area;   /* layout, pixels */
    bool          mouse_tracking;
    GrCpuMark     cpu_mark;                      /* the window thread's share per processor */
    int           comp_ui;                       /* the interface, as a component */
    int           budget_frame;                  /* a frame's work against the screen's refresh */
    UINT          dpi;
    int           w, h;
    bool          active, minimized, occluded, shown;
    bool          reduced_motion;
    GrRectI       damage;
    GrFrameStat   fstat;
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

/* ---- Small helpers ------------------------------------------------------------------------------- */

static void widen(const char* s, wchar_t* out, int cap) {
    int i = 0;
    for (; s[i] && i < cap - 1; ++i) out[i] = (wchar_t)(unsigned char)s[i];
    out[i] = 0;
}

static float scale_of(const App* a) { return (float)a->dpi / 96.0f; }

/* Something to draw: a frame is asked for. The window draws when its message comes, from the main loop or
   from any loop Windows runs on this thread (moving, sizing, menus, dialogs); nothing here waits. */
static void frame_kick(App* a) {
    if (!gr_recti_empty(a->damage) && !a->damage_since) a->damage_since = gr_clock_ticks();
    if (!a->has_dev || !a->swap.sc || a->minimized || a->occluded || !a->shown || a->swap.pending || gr_recti_empty(a->damage)) return;
    gr_framestat_damage(&a->fstat);
    if (a->frame_token || !a->swap.waitable) {
        /* A full queue refuses it: then nothing is on its way, and the next kick (or the watchdog) tries again */
        if (!a->draw_posted) a->draw_posted = PostMessageW(a->hwnd, WM_GR_DRAW, 0, 0) != 0;
        return;
    }
    gr_pace_arm(&a->pace);
}

/* Four times a second: whatever message was lost (a full queue refuses posts; a signal can be missed),
   nothing waits for it for long. Events left in their queue are dispatched; windows that have waited
   too long to draw start over (the same for floats). */
static void watchdog(App* a) {
    const int64_t now = gr_clock_ticks();
    if (gr_events_pending()) gr_events_dispatch();
    if (gr_recti_empty(a->damage)) { a->damage_since = 0; a->healed = false; }
    else if (!a->damage_since) a->damage_since = now;
    else if (a->has_dev && a->swap.sc && !a->minimized && !a->occluded && a->shown) {
        const double age = gr_clock_ticks_ms(now - a->damage_since);
        if (age >= 250.0) {
            a->draw_posted = false;
            if (a->pace.armed && a->pace.took && gr_pace_cancel(&a->pace)) a->frame_token = true;
            if (a->swap.pending && (!a->pace.retry_armed || a->pace.retry_lost)) {
                InterlockedExchange(&a->pace.retry_lost, 0);
                a->pace.retry_armed = false;
                if (gr_swap_retry(&a->swap, &a->dev) == DXGI_ERROR_WAS_STILL_DRAWING) gr_pace_retry_on(&a->pace, a->swap.retry);
                else a->frame_token = false;
            }
            InterlockedExchange(&a->pace.lost, 0);
            if (age >= 1000.0) {
                gr_pace_retry_off(&a->pace);
                gr_pace_cancel(&a->pace);
                a->swap.pending = false;
                a->frame_token = true;
            }
            if (!a->healed) { a->healed = true; gr_log("Frames   main waited %.0f ms to draw: started over", age); }
            frame_kick(a);
        }
    }
    gr_ws_watch(&a->ws, now);
}

static void invalidate(App* a, GrRectI r) {
    GrRectI full = { 0, 0, a->w, a->h };
    if (gr_recti_empty(r)) return;
    r.x0 = GR_MAX(r.x0, 0); r.y0 = GR_MAX(r.y0, 0); r.x1 = GR_MIN(r.x1, full.x1); r.y1 = GR_MIN(r.y1, full.y1);
    if (gr_recti_empty(r)) return;
    a->damage = gr_recti_union(a->damage, r);
    frame_kick(a);
}

static void invalidate_all(App* a) {
    a->damage = (GrRectI){ 0, 0, a->w, a->h };
    a->full_present = true;
    a->stale_buffers = 2;
    frame_kick(a);
}

static GrRectI titlebar_rect(const App* a) { return (GrRectI){ 0, 0, a->w, (int)ceilf(GR_TITLEBAR_DIP * scale_of(a)) + 1 }; }

static GrRectI statusbar_rect(const App* a) {
    if (!a->status_visible) return (GrRectI){ 0, 0, 0, 0 };
    int h = (int)ceilf(GR_STATUSBAR_DIP * scale_of(a)) + 1;
    return (GrRectI){ 0, a->h - h, a->w, a->h };
}

static GrUi ui_of(App* a, float dt) {
    GrUi ui = { a->canvas, a->fonts, a->icons, scale_of(a), dt, a->active, a->reduced_motion, &a->dev, a };
    return ui;
}

/* Where everything goes: title bar, menus, docked panels, work area, status bar */
static void layout(App* a, GrUi* ui) {
    gr_titlebar_layout(&a->title, ui, (float)a->w);
    gr_menubar_layout(&a->menubar, ui, a->title.menu_w - gr_px(ui, 4.0f), 0.0f, a->title.height);
    const float sh = a->status_visible ? gr_statusbar_height(ui) : 0.0f;
    a->status_r = (GrRectF){ 0.0f, (float)a->h - sh, (float)a->w, sh };
    a->dock_area = (GrRectF){ 0.0f, a->title.height, (float)a->w, fmaxf(0.0f, (float)a->h - a->title.height - sh) };
    a->work_r = gr_ws_layout(&a->ws, ui, a->dock_area);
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
    gr_ws_set_motion(&a->ws, a->reduced_motion);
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
    /* A fault was contained: first of all, until Greedy is started again */
    wchar_t ft[160] = L"";
    wcsncpy(ft, gr_studio_notice(), 159);
    if (gr_fault_contained()) wcscpy(ft, L"Something failed and was stopped: restart Greedy when you can");
    set_item(a, ITEM_FAULT, GR_STATUS_LEFT, -1, GR_C_WARN, ft);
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
        /* The interface's frame budget follows the screen it is on */
        if (hz > 1.0) gr_budget_set_period(a->budget_frame, (GrTime)(1e9 / hz), 0);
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
    gr_pace_bind(&a->pace, NULL);              /* before its object goes with the swap chain */
    gr_pace_retry_off(&a->pace);
    gr_ws_device_lost(&a->ws);                 /* its windows' swap chains and surfaces first: they are the device's */
    gr_preview_device_lost();
    gr_pictures_lost();
    gr_scene_draw_lost();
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
    if (!gr_device_create(&a->dev, luid)) {
        gr_incident(GR_INC_ERROR, a->comp_ui, "gpu.device", "no graphics device could be made");
        return false;
    }
    a->has_dev = true;
    a->ui_gpu = a->dev.warp ? -1 : gr_gpu_find(&a->hw.gpus, a->dev.luid);
    if (!gr_swap_create(&a->swap, &a->dev, a->hwnd, a->w, a->h) || !gr_canvas_bind(a->canvas, &a->dev)) {
        char n8[160];
        gr_incident(GR_INC_ERROR, a->comp_ui, "gpu.swapchain", "swap chain or canvas failed on %s", gr_utf8(a->dev.name, n8, 160));
        gpu_down(a);
        return false;
    }
    gr_pace_bind(&a->pace, a->swap.waitable);
    gr_device_set_notify(&a->dev, a->hwnd, WM_GR_GPU);
    char name[160];
    gr_log("Device   UI on %s (feature level %s%s) in %.1f ms", gr_utf8(a->dev.name, name, sizeof name),
           gr_gpu_level((uint32_t)a->dev.level), a->dev.warp ? ", WARP" : "", gr_clock_ticks_ms(gr_clock_ticks() - t0));
    invalidate_all(a);
    update_status(a);
    gr_ws_device_new(&a->ws, &a->dev);
    gr_preview_use_device(&a->dev);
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

static void draw_empty_state(GrUi* ui, GrRectF area) {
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
}

static bool menu_state(void* ctx, int cmd, bool* checked) {
    (void)ctx;
    *checked = gr_cmd_checked(cmd);
    return gr_cmd_enabled(cmd);
}

/* Stress tests (GREEDY_FRAMESTATS=1): GREEDY_TEST_PREVIEW=screen shows the first screen in the preview,
   live, as an operator would by clicking it */
static void test_preview(void) {
    static bool done;
    wchar_t v[16] = { 0 };
    if (done || !GetEnvironmentVariableW(L"GREEDY_TEST_PREVIEW", v, 16) || wcscmp(v, L"screen")) return;
    GrResInfo r[8];
    const int n = gr_res_list(GR_RES_DISPLAY, r, 8, false);
    if (n <= 0) return;
    done = true;
    GrPreviewSource s;
    memset(&s, 0, sizeof s);
    s.kind = GR_PREVIEW_SCREEN;
    s.res = r[0].id;
    s.ext = r[0].ext;
    wcsncpy(s.name, r[0].name, 127);
    gr_preview_show(&s);
}

static bool acquire_frame(App* a, DWORD timeout_ms) {
    if (a->frame_token || !a->swap.waitable) return true;
    a->frame_token = WaitForSingleObjectEx(a->swap.waitable, timeout_ms, TRUE) == WAIT_OBJECT_0;
    return a->frame_token;
}


/* A mouse move with a newer one for the same window already queued behind it, with the same buttons:
   only the newest matters (Windows does the same with real input; a program posting moves may not) */
static bool stale_move(const MSG* m) {
    if (m->message != WM_MOUSEMOVE && m->message != WM_NCMOUSEMOVE) return false;
    MSG n;
    const bool stale = PeekMessageW(&n, m->hwnd, m->message, m->message, PM_NOREMOVE | PM_NOYIELD) && n.wParam == m->wParam;
    if (stale) gr_framestat_merged();
    return stale;
}

static void render_frame(App* a);
static void render(App* a) {
    g_gr_drawing++;
    render_frame(a);
    g_gr_drawing--;
}

/* Inside a flood of messages sent from other threads (gr_pace_sent): what has waited more than a few
   frames is drawn now, here and in every float */
static void unstarve(int64_t now) {
    App* a = &g_app;
    if (a->has_dev && a->shown && !a->occluded && !a->minimized && !a->swap.pending && !gr_recti_empty(a->damage) &&
        a->damage_since && gr_clock_ticks_ms(now - a->damage_since) >= 40.0) {
        if (a->pace.armed && a->pace.took && gr_pace_cancel(&a->pace)) a->frame_token = true;
        if (a->frame_token || !a->swap.waitable) render(a);
    }
    gr_ws_unstarve(&a->ws, now);
}

static void render_frame(App* a) {
    if (!a->has_dev || a->minimized || !a->swap.sc || a->swap.pending || a->w <= 0 || a->h <= 0) return;
    if (gr_device_behind(&a->dev)) return;     /* the card is busy: drawn when it catches up (WM_GR_GPU) */
    const int64_t t0 = gr_clock_ticks();
    const GrTime m0 = gr_mclock_at(t0);
    float dt = a->animating ? (float)(gr_clock_ticks_ms(t0 - a->last_frame) / 1000.0) : 1.0f / 60.0f;
    dt = GR_CLAMP(dt, 0.0f, 0.05f);
    a->last_frame = t0;

    GrUi ui = ui_of(a, dt);
    a->title.maximized = gr_frame_maximized(a->hwnd);
    bool moving = false;
    const GrRectI damage = a->damage;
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
            const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(a->work_r));
            draw_empty_state(&ui, a->work_r);
            gr_canvas_clip(c, outer);
        }
        /* Each panel draws inside its own guard: one that crashes is stopped, the rest goes on */
        gr_ws_draw(&a->ws, &ui);
        if (a->status_visible && gr_canvas_visible(c, a->status_r)) gr_statusbar_draw(&a->status, &ui, a->status_r);
        gr_menu_draw(&a->menubar, &ui, menu_state, a);
        gr_tooltip_draw(&ui, (float)a->w, (float)a->h);
        if (gr_canvas_end(c, &a->dev)) break;
    }
    /* The buffer being drawn last held the image of two frames ago: it lacks this frame's changes and
       the previous frame's. Only those are copied; the compositor is told only about this frame's. */
    const GrRectI all = { 0, 0, a->w, a->h };
    const GrRectI drawn = gr_recti_empty(damage) || a->full_present ? all : damage;
    const GrRectI copy = a->stale_buffers > 0 ? all : gr_recti_union(drawn, a->prev_damage);
    gr_canvas_copy(a->canvas, &a->dev, a->swap.back, copy);
    const int64_t t1 = gr_clock_ticks();
    const double cpu_ms = gr_clock_ticks_ms(t1 - t0);
    gr_budget_report(a->budget_frame, m0, gr_mclock_at(t1), 0);

    RECT dirty = { drawn.x0, drawn.y0, drawn.x1, drawn.y1 };
    const bool partial = !a->full_present;
    HRESULT hr = gr_swap_present(&a->swap, &a->dev, partial ? &dirty : NULL, partial ? 1 : 0);
    gr_device_frame_sent(&a->dev);
    /* The card busy: this frame goes out when it has caught up; the thread never waits for it */
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) gr_pace_retry_on(&a->pace, a->swap.retry);
    else a->frame_token = false;
    a->full_present = false;
    if (a->stale_buffers > 0) a->stale_buffers--;
    a->prev_damage = drawn;
    a->damage = (GrRectI){ 0, 0, 0, 0 };
    a->damage_since = 0;
    a->healed = false;
    a->animating = moving;
    a->anim_area = moving ? buttons_rect(a) : (GrRectI){ 0, 0, 0, 0 };
    if (moving) invalidate(a, a->anim_area);
    a->redrawn_last = (double)(drawn.x1 - drawn.x0) * (double)(drawn.y1 - drawn.y0) / ((double)a->w * (double)a->h);
    a->redrawn_sum += a->redrawn_last;
    a->frames++;
    a->cpu_ms_last = cpu_ms;
    gr_framestat_frame(&a->fstat, cpu_ms);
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

    /* Also inside Windows' move and resize loops, where the main loop doesn't run */
    gr_cpuacct_note(&a->cpu_mark);

    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || gr_device_lost(&a->dev)) {
        gr_incident(GR_INC_ERROR, a->comp_ui, "gpu.lost", "graphics device lost (0x%08lX): making it again", (unsigned long)hr);
        gpu_down(a);
        gpu_up(a);
    } else if (a->swap.occluded && !a->occluded) {
        a->occluded = true;                    /* nothing to see: stop drawing, look again now and then */
        SetTimer(a->hwnd, TIMER_OCCLUDED, 500, NULL);
    }
}

/* Draws now, inside the message (resizing): the window never shows stale content. The pool's wait is
   stopped first, so the two never compete for the same frame. */
static void render_now(App* a) {
    if (gr_recti_empty(a->damage)) invalidate_all(a);
    if (gr_pace_cancel(&a->pace)) a->frame_token = true;
    acquire_frame(a, 40);
    render(a);
}

static bool wants_frame(const App* a) {
    return a->has_dev && !a->minimized && !a->occluded && !a->swap.pending && !gr_recti_empty(a->damage);
}

/* ---- Workspace host ------------------------------------------------------------------------------ */

static void ws_invalidate(void* ctx, GrRectI r) { invalidate((App*)ctx, r); }
static void ws_render_now(void* ctx) { frame_kick((App*)ctx); }    /* drawn at the next frame, inside any loop */
static void ws_relayout(void* ctx) { relayout((App*)ctx); }
static GrUi ws_ui(void* ctx) { return ui_of((App*)ctx, 0.0f); }
static GrDevice* ws_device(void* ctx) { App* a = (App*)ctx; return a->has_dev ? &a->dev : NULL; }

static void ws_active(void* ctx, bool on) {
    App* a = (App*)ctx;
    a->active = on;
    gr_ws_set_active(&a->ws, on);
    invalidate(a, titlebar_rect(a));
    invalidate(a, statusbar_rect(a));
}

static void ws_key(void* ctx, UINT vk) {
    (void)ctx;
    const int cmd = gr_cmd_for_key(vk, GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_MENU) < 0);
    if (cmd) gr_cmd_run(cmd, 0);
}

static GrPerfmonExtra perf_extra(void* ctx) {
    const App* a = (const App*)ctx;
    GrPerfmonExtra e;
    memset(&e, 0, sizeof e);
    e.frame_ms = a->shown_ms;
    e.redrawn = a->shown_redrawn;
    e.shapes = a->shown_shapes;
    e.culled = a->shown_culled;
    e.workers = gr_jobs_workers();
    e.busy = gr_jobs_busy();
    e.pending = gr_jobs_pending();
    e.ui_gpu = a->ui_gpu;
    e.compute_gpu = gr_hw_gpu_for_compute(&a->hw);
    return e;
}

/* ---- Commands ------------------------------------------------------------------------------------ */

static void cmd_exit(void* ctx, int64_t arg) { (void)arg; PostMessageW(((App*)ctx)->hwnd, WM_CLOSE, 0, 0); }

static void cmd_statusbar(void* ctx, int64_t arg) {
    (void)arg;
    App* a = (App*)ctx;
    a->status_visible = !a->status_visible;
    gr_put_bool("view.statusbar", a->status_visible);
    gr_event_post(GR_EV_LAYOUT, 0, 0, NULL);
    relayout(a);
    invalidate_all(a);
}
static bool chk_statusbar(void* ctx) { return ((App*)ctx)->status_visible; }

static void toggle_panel(App* a, GrPanel* p) { if (p) gr_ws_open(&a->ws, p, !gr_ws_is_open(&a->ws, p)); }
static void cmd_perf(void* ctx, int64_t arg)  { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->perf_panel); }
static void cmd_io(void* ctx, int64_t arg)    { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->io_panel); }
static void cmd_media(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->media_panel); }
static bool chk_perf(void* ctx)  { App* a = (App*)ctx; return a->perf_panel && gr_ws_is_open(&a->ws, a->perf_panel); }
static bool chk_io(void* ctx)    { App* a = (App*)ctx; return a->io_panel && gr_ws_is_open(&a->ws, a->io_panel); }
static bool chk_media(void* ctx) { App* a = (App*)ctx; return a->media_panel && gr_ws_is_open(&a->ws, a->media_panel); }
static void cmd_preview(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->preview_panel); }
static bool chk_preview(void* ctx) { App* a = (App*)ctx; return a->preview_panel && gr_ws_is_open(&a->ws, a->preview_panel); }
static void cmd_props(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->props_panel); }
static void cmd_composer(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->composer_panel); }
static bool chk_composer(void* ctx) { App* a = (App*)ctx; return a->composer_panel && gr_ws_is_open(&a->ws, a->composer_panel); }
static void cmd_tasks(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->tasks_panel); }
static bool chk_tasks(void* ctx) { App* a = (App*)ctx; return a->tasks_panel && gr_ws_is_open(&a->ws, a->tasks_panel); }
static void cmd_names(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->names_panel); }
static bool chk_names(void* ctx) { App* a = (App*)ctx; return a->names_panel && gr_ws_is_open(&a->ws, a->names_panel); }
static void cmd_mixer(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->mixer_panel); }
static bool chk_mixer(void* ctx) { App* a = (App*)ctx; return a->mixer_panel && gr_ws_is_open(&a->ws, a->mixer_panel); }
static void cmd_audioproc(void* ctx, int64_t arg) { (void)arg; toggle_panel((App*)ctx, ((App*)ctx)->audioproc_panel); }
static bool chk_audioproc(void* ctx) { App* a = (App*)ctx; return a->audioproc_panel && gr_ws_is_open(&a->ws, a->audioproc_panel); }
static bool chk_props(void* ctx) { App* a = (App*)ctx; return a->props_panel && gr_ws_is_open(&a->ws, a->props_panel); }
/* A Greedy bus selected: Properties is where it is edited, so it comes up (once per selection) */
static void on_selection(void* ctx, const GrEvent* e) {
    App* a = (App*)ctx;
    GrResInfo r;
    if (e->a != GR_SEL_RESOURCE || !a->props_panel || !gr_res_get((GrResId)e->b, &r) || r.kind != GR_RES_ASIO_BUS) return;
    const uint32_t seq = gr_selection().seq;
    if (seq == a->sel_shown) return;
    a->sel_shown = seq;
    gr_ws_open(&a->ws, a->props_panel, true);
}
/* The production changed: a transition or a task started, so the studio is advanced every frame until it ends */
static void on_studio(void* ctx, const GrEvent* e) {
    (void)e;
    App* a = (App*)ctx;
    if (!a->studio_fast && gr_studio_busy()) { a->studio_fast = true; SetTimer(a->hwnd, TIMER_STUDIO, 15, NULL); }
}
/* Something was sent to the Preview: it opens, or comes to the front of its group */
static void on_preview_source(void* ctx, const GrEvent* e) {
    App* a = (App*)ctx;
    if (e->a == GR_PREVIEW_SOURCE && a->preview_panel) gr_ws_open(&a->ws, a->preview_panel, true);
}

/* Buses: made here, listed in the I/O Browser, edited in Properties. bus >= 0: that one is selected. front: asked
   from outside (a driver's control panel), so Greedy comes to the front; never when the operator is already in it */
static void show_buses(App* a, int bus, bool front) {
    if (a->io_panel && !gr_ws_is_open(&a->ws, a->io_panel)) gr_ws_open(&a->ws, a->io_panel, true);
    if (bus >= 0) {
        static GrResInfo list[GR_BUS_MAX];
        const int n = GR_MIN(gr_res_list(GR_RES_ASIO_BUS, list, GR_BUS_MAX, false), GR_BUS_MAX);
        for (int i = 0; i < n; ++i) if (list[i].ext == (uint64_t)bus) { gr_select_resource(list[i].id); break; }
        if (a->props_panel) gr_ws_open(&a->ws, a->props_panel, true);
    }
    if (!front) return;
    if (IsIconic(a->hwnd)) ShowWindow(a->hwnd, SW_RESTORE);
    SetForegroundWindow(a->hwnd);
}
static void cmd_bus_add(void* ctx, int64_t arg) {
    (void)arg;
    const int n = gr_bus_add(NULL);
    if (n < 0) gr_incident(GR_INC_WARN, gr_comp_register("asio.buses"), "bus.full", "no bus could be added (%d at most)", GR_BUS_MAX);
    else show_buses((App*)ctx, n, false);
}
static void cmd_bus_remove(void* ctx, int64_t arg) { (void)ctx; if (arg >= 0) gr_bus_remove((uint32_t)arg); }
static void cmd_bus_register(void* ctx, int64_t arg) { (void)arg; gr_buses_register(((App*)ctx)->hwnd); }
static bool can_bus_register(void* ctx) { (void)ctx; return gr_buses_registration_needed() && !gr_buses_registering(); }

/* Opening a file or a link with its program: the shell may take seconds (a slow association, a synced
   folder, a browser starting), so it is asked on a thread of its own */
static DWORD WINAPI shell_open_thread(void* arg) {
    wchar_t* what = (wchar_t*)arg;
    const HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ShellExecuteW(NULL, L"open", what, NULL, NULL, SW_SHOWNORMAL);
    if (SUCCEEDED(co)) CoUninitialize();
    free(what);
    return 0;
}

static void shell_open(const wchar_t* what) {
    wchar_t* copy = _wcsdup(what);
    if (!copy) return;
    HANDLE t = CreateThread(NULL, 0, shell_open_thread, copy, 0, NULL);
    if (t) CloseHandle(t); else free(copy);
}

static void open_file(App* a, const wchar_t* name) {
    (void)a;
    wchar_t path[MAX_PATH * 2];
    swprintf(path, GR_COUNT(path), L"%ls%ls", gr_exe_dir(), name);
    shell_open(path);
}
static void cmd_log(void* ctx, int64_t arg)       { (void)arg; open_file((App*)ctx, L"greedy.log"); }
static void cmd_incidents(void* ctx, int64_t arg) { (void)arg; open_file((App*)ctx, L"incidents.jsonl"); }
static void cmd_website(void* ctx, int64_t arg) {
    (void)arg;
    (void)ctx;
    shell_open(L"https://github.com/alvin-wrn/greedy");
}

/* Edit: undo is the production's; the rest go to the panel last pressed, as its keys */
static void cmd_undo(void* ctx, int64_t arg) { (void)ctx; (void)arg; gr_studio_undo(false); }
static void cmd_redo(void* ctx, int64_t arg) { (void)ctx; (void)arg; gr_studio_undo(true); }
static bool can_undo(void* ctx) { (void)ctx; return gr_studio_can_undo(false); }
static bool can_redo(void* ctx) { (void)ctx; return gr_studio_can_undo(true); }
static bool can_edit(void* ctx) { (void)ctx; return gr_panel_last() != NULL; }
static void edit_key(App* a, UINT vk, bool ctrl) {
    GrPanel* p = gr_panel_last();
    if (!p) return;
    if (gr_ws_focus(&a->ws, p)) SetFocus(a->hwnd);
    gr_panel_key(p, vk, ctrl, false);
}
static void cmd_edit_x(void* ctx, int64_t arg) { (void)arg; edit_key((App*)ctx, 'X', true); }
static void cmd_edit_c(void* ctx, int64_t arg) { (void)arg; edit_key((App*)ctx, 'C', true); }
static void cmd_edit_v(void* ctx, int64_t arg) { (void)arg; edit_key((App*)ctx, 'V', true); }
static void cmd_edit_d(void* ctx, int64_t arg) { (void)arg; edit_key((App*)ctx, 'D', true); }
static void cmd_edit_a(void* ctx, int64_t arg) { (void)arg; edit_key((App*)ctx, 'A', true); }
static void cmd_edit_f2(void* ctx, int64_t arg) { (void)arg; edit_key((App*)ctx, VK_F2, false); }
static void cmd_edit_del(void* ctx, int64_t arg) { (void)arg; edit_key((App*)ctx, VK_DELETE, false); }

static void register_commands(App* a) {
    const GrCmdDef defs[] = {
        { "app.exit",             L"Exit",                  L"Alt+F4",       0,   false, false, false, cmd_exit, NULL, NULL, a },
        { "edit.undo",            L"Undo",                  L"Ctrl+Z",       'Z', true,  false, false, cmd_undo, can_undo, NULL, a },
        { "edit.redo",            L"Redo",                  L"Ctrl+Y",       'Y', true,  false, false, cmd_redo, can_redo, NULL, a },
        { "edit.redo2",           L"Redo",                  L"Ctrl+Shift+Z", 'Z', true,  true,  false, cmd_redo, can_redo, NULL, a },
        { "edit.cut",             L"Cut",                   L"Ctrl+X",       0,   false, false, false, cmd_edit_x, can_edit, NULL, a },
        { "edit.copy",            L"Copy",                  L"Ctrl+C",       0,   false, false, false, cmd_edit_c, can_edit, NULL, a },
        { "edit.paste",           L"Paste",                 L"Ctrl+V",       0,   false, false, false, cmd_edit_v, can_edit, NULL, a },
        { "edit.duplicate",       L"Duplicate",             L"Ctrl+D",       0,   false, false, false, cmd_edit_d, can_edit, NULL, a },
        { "edit.rename",          L"Rename",                L"F2",           0,   false, false, false, cmd_edit_f2, can_edit, NULL, a },
        { "edit.delete",          L"Delete",                L"Del",          0,   false, false, false, cmd_edit_del, can_edit, NULL, a },
        { "edit.all",             L"Select All",            L"Ctrl+A",       0,   false, false, false, cmd_edit_a, can_edit, NULL, a },
        { "view.statusbar",       L"Status Bar",            NULL,            0,   false, false, false, cmd_statusbar, NULL, chk_statusbar, a },
        { "window.io_browser",    L"I/O Browser",           L"Ctrl+Shift+I", 'I', true,  true,  false, cmd_io, NULL, chk_io, a },
        { "window.media_browser", L"Media Browser",         L"Ctrl+Shift+E", 'E', true,  true,  false, cmd_media, NULL, chk_media, a },
        { "window.preview",       L"Preview",               L"Ctrl+Shift+P", 'P', true,  true,  false, cmd_preview, NULL, chk_preview, a },
        { "window.composer",      L"Scene Composer",        L"Ctrl+Shift+C", 'C', true,  true,  false, cmd_composer, NULL, chk_composer, a },
        { "window.tasks",         L"Timeline",              L"Ctrl+Shift+T", 'T', true,  true,  false, cmd_tasks, NULL, chk_tasks, a },
        { "window.names",         L"IDs & Classes",         L"Ctrl+Shift+L", 'L', true,  true,  false, cmd_names, NULL, chk_names, a },
        { "window.mixer",         L"Mixer",                 L"Ctrl+Shift+X", 'X', true,  true,  false, cmd_mixer, NULL, chk_mixer, a },
        { "window.audioproc",     L"Audio Processing",      L"Ctrl+Shift+A", 'A', true,  true,  false, cmd_audioproc, NULL, chk_audioproc, a },
        { "window.properties",    L"Properties",            L"Ctrl+Shift+R", 'R', true,  true,  false, cmd_props, NULL, chk_props, a },
        { "window.perfmon",       L"Performance Monitor",   L"Ctrl+Shift+M", 'M', true,  true,  false, cmd_perf, NULL, chk_perf, a },
        { "asio.bus.add",         L"New ASIO Bus",          NULL,            0,   false, false, false, cmd_bus_add, NULL, NULL, a },
        { "asio.bus.remove",      L"Remove ASIO Bus",       NULL,            0,   false, false, false, cmd_bus_remove, NULL, NULL, a },
        { "asio.bus.register",    L"List Buses as ASIO Drivers", NULL,      0,   false, false, false, cmd_bus_register, can_bus_register, NULL, a },
        { "help.log",             L"Open Log File",         NULL,            0,   false, false, false, cmd_log, NULL, NULL, a },
        { "help.incidents",       L"Open Incident Log",     NULL,            0,   false, false, false, cmd_incidents, NULL, NULL, a },
        { "help.website",         L"Greedy on GitHub",      NULL,            0,   false, false, false, cmd_website, NULL, NULL, a },
    };
    for (size_t i = 0; i < GR_COUNT(defs); ++i) gr_cmd_add(&defs[i]);
    /* The menus, from the commands they name */
    for (size_t m = 0; m < GR_COUNT(kMenuDefs); ++m) {
        int n = 0;
        for (int k = 0; k < 12 && kMenuDefs[m].cmds[k]; ++k) {
            GrMenuItem* it = &a->menu_items[m][n];
            if (!strcmp(kMenuDefs[m].cmds[k], "-")) { it->label = NULL; it->shortcut = NULL; it->cmd = 0; n++; continue; }
            const int id = gr_cmd_find(kMenuDefs[m].cmds[k]);
            const GrCmdDef* c = gr_cmd_get(id);
            if (!c) continue;
            it->label = c->label;
            it->shortcut = c->keys;
            it->cmd = id;
            n++;
        }
        a->menus[m] = (GrMenu){ kMenuDefs[m].title, kMenuDefs[m].mnemonic, a->menu_items[m], n };
    }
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

/* ---- Menus --------------------------------------------------------------------------------------- */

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

/* ---- Mouse --------------------------------------------------------------------------------------- */

static void on_mouse_move(App* a, float x, float y) {
    relayout(a);
    if (!a->mouse_tracking) {
        TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, a->hwnd, 0 };
        a->mouse_tracking = TrackMouseEvent(&tme) != 0;
    }
    if (gr_ws_dragging(&a->ws)) { gr_ws_mouse_move(&a->ws, x, y); return; }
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
    gr_ws_mouse_move(&a->ws, x, y);
}

static void on_mouse_leave(App* a) {
    a->mouse_tracking = false;
    if (a->menubar.hover >= 0) { a->menubar.hover = -1; invalidate(a, gr_recti_of(gr_menubar_rect(&a->menubar))); }
    if (a->menubar.open >= 0 && !a->menubar.keyboard && a->menubar.hot >= 0) { a->menubar.hot = -1; invalidate_menus(a); }
    gr_ws_mouse_leave(&a->ws);
}

static void on_mouse_down(App* a, float x, float y, int clicks) {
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
    gr_ws_mouse_down(&a->ws, x, y, clicks);
}

static void on_mouse_up(App* a, float x, float y) {
    relayout(a);
    GrMenuBar* m = &a->menubar;
    if (m->open >= 0) {
        const int it = gr_menu_hit(m, x, y);
        if (it >= 0) {
            const int cmd = m->menus[m->open].items[it].cmd;
            open_menu(a, -1, false);
            gr_cmd_run(cmd, 0);
        }
        return;
    }
    gr_ws_mouse_up(&a->ws, x, y);
}

/* ---- Events from the rest of Greedy -------------------------------------------------------------- */

static void on_layout(void* ctx, const GrEvent* e) {
    (void)e;
    App* a = (App*)ctx;
    SetTimer(a->hwnd, TIMER_SAVE, SAVE_DELAY_MS, NULL);      /* batched: one save after a burst of changes */
}

static void on_component(void* ctx, const GrEvent* e) {
    App* a = (App*)ctx;
    if (e->b == GR_COMP_FAULTED) { update_status(a); invalidate_all(a); }          /* the monitor and any panel that shows it */
}

static bool dnd_to_screen(void* ctx, const GrPanel* p, float x, float y, POINT* out) { return gr_ws_to_screen((GrWorkspace*)ctx, p, x, y, out); }
static GrPanel* dnd_panel_at(void* ctx, POINT s, float* x, float* y) { return gr_ws_panel_at((GrWorkspace*)ctx, s, x, y); }

/* A signal, wherever it comes from; and whether any task waits for one like it (a kind, or this very one) */
static bool heard_signal(void* ctx, const GrSignal* s) { (void)ctx; return gr_studio_signal(s) > 0; }
static bool has_signal(void* ctx, uint32_t kind) {
    (void)ctx;
    const GrProduction* P = gr_studio();
    for (size_t i = 0; i < P->tasks.count; ++i) for (size_t k = 0; k < P->tasks.items[i].signals.count; ++k) if (P->tasks.items[i].signals.items[k].kind == kind) return true;
    return false;
}

static void proc_open(void* ctx, GrPanel* p, bool open) {
    App* a = (App*)ctx;
    if (open) gr_ws_open_small(&a->ws, p, 760.0f, 540.0f); else gr_ws_open(&a->ws, p, false);
}
static bool proc_is_open(void* ctx, GrPanel* p) { return gr_ws_is_open(&((App*)ctx)->ws, p); }

static void save_window(App* a) {
    WINDOWPLACEMENT wp = { sizeof wp, 0, 0, { 0, 0 }, { 0, 0 }, { 0, 0, 0, 0 } };
    if (GetWindowPlacement(a->hwnd, &wp)) {
        gr_put_rect("window.rect", &wp.rcNormalPosition);
        gr_put_bool("window.maximized", wp.showCmd == SW_SHOWMAXIMIZED || (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED)));
    }
    gr_put_bool("view.statusbar", a->status_visible);
    gr_ws_save(&a->ws);
}

/* ---- Window procedure ---------------------------------------------------------------------------- */

static LRESULT wndproc_body(HWND h, UINT msg, WPARAM wp, LPARAM lp);

/* Every message: timed when measuring (sent ones never pass the loop), and a flood of sent ones
   doesn't hold frames back (gr_pace_sent) */
static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    const int64_t t0 = g_framestat_on ? gr_clock_ticks() : 0;
    const LRESULT r = wndproc_body(h, msg, wp, lp);
    if (g_framestat_on && (InSendMessage() || g_framestat_fetching)) gr_framestat_busy(gr_clock_ticks_ms(gr_clock_ticks() - t0), msg | (g_framestat_fetching ? 0x10000u : 0u));
    gr_pace_sent();
    return r;
}

static LRESULT wndproc_body(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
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
#ifdef GR_TEST_HOVER
            return 0;           /* test builds driven by posted moves: the real cursor is elsewhere */
#endif
            on_mouse_leave(a);
            return 0;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            on_mouse_down(a, (float)(short)LOWORD(lp), (float)(short)HIWORD(lp), msg == WM_LBUTTONDBLCLK ? 2 : 1);
            return 0;

        case WM_MOUSEWHEEL: {
            POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
            ScreenToClient(h, &p);
            relayout(a);
            gr_ws_wheel(&a->ws, (float)p.x, (float)p.y, -(float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 48.0f * scale_of(a));
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT p;
                GetCursorPos(&p);
                ScreenToClient(h, &p);
                if (a->menubar.open < 0 && gr_ws_set_cursor(&a->ws, (float)p.x, (float)p.y)) return TRUE;
            }
            break;

        case WM_CAPTURECHANGED:
            if ((HWND)lp != h) gr_ws_capture_lost(&a->ws);
            break;

        case WM_KEYDOWN: {
            const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
            if (a->menubar.open >= 0) {
                GrUi ui = ui_of(a, 0.0f);
                invalidate_menus(a);
                const int cmd = gr_menu_key(&a->menubar, &ui, (UINT)wp, menu_state, a);
                invalidate_menus(a);
                if (cmd) gr_cmd_run(cmd, 0);
                return 0;
            }
            if (!(lp & (1 << 30)) && gr_signals_key((UINT)wp, a->ws.focus && a->ws.focus->typing)) return 0;
            if (gr_ws_key(&a->ws, (UINT)wp, ctrl, shift)) return 0;
            const int cmd = gr_cmd_for_key((UINT)wp, ctrl, shift, false);
            if (cmd) { gr_cmd_run(cmd, 0); return 0; }
            break;
        }
        case WM_CHAR:
            if (a->menubar.open < 0 && gr_ws_char(&a->ws, (wchar_t)wp)) return 0;
            break;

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

        case WM_RBUTTONUP:
            relayout(a);
            if (a->menubar.open < 0) gr_ws_context(&a->ws, (float)(short)LOWORD(lp), (float)(short)HIWORD(lp));
            return 0;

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
            /* The same size (a move, a restore to where it was): the buffers stay, and so does whatever is
               on its way (a frame signal, a present to try again); it is only drawn again in its turn */
            if (a->has_dev && a->swap.sc && a->swap.w == a->w && a->swap.h == a->h) {
                invalidate_all(a);
                if (a->shown) SetTimer(h, TIMER_SAVE, SAVE_DELAY_MS, NULL);
                return 0;
            }
            if (a->has_dev && !gr_swap_resize(&a->swap, &a->dev, a->w, a->h)) {
                gr_incident(GR_INC_ERROR, a->comp_ui, "gpu.resize", "swap chain resize to %dx%d failed: making the device again", a->w, a->h);
                gpu_down(a);
                gpu_up(a);
            }
            /* A new buffer set, none of it queued: this frame's present can't wait, so it needs no frame
               signal (one already given is taken, never left to add a frame of latency) */
            gr_pace_retry_off(&a->pace);
            gr_pace_cancel(&a->pace);
            if (a->swap.waitable) WaitForSingleObject(a->swap.waitable, 0);
            a->frame_token = true;
            invalidate_all(a);
            if (a->shown) { render_now(a); SetTimer(h, TIMER_SAVE, SAVE_DELAY_MS, NULL); }
            return 0;

        case WM_MOVE:
            if (a->shown) SetTimer(h, TIMER_SAVE, SAVE_DELAY_MS, NULL);
            break;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            EndPaint(h, &ps);
            if (a->shown) invalidate_all(a);  /* drawn at the next frame: painting never waits */
            return 0;
        }
        case WM_GR_FRAME:
            if (gr_pace_take(&a->pace, lp)) a->frame_token = true;
            if (wants_frame(a) && a->frame_token) render(a);
            return 0;

        case WM_GR_GPU:
            /* The card caught up: every window that held a frame back draws it */
            a->dev.waiting = false;
            frame_kick(a);
            gr_ws_kick(&a->ws);
            return 0;

        case WM_GR_RETRY:
            a->pace.retry_armed = false;
            if (!a->has_dev || !a->swap.pending) return 0;
            if (gr_swap_retry(&a->swap, &a->dev) == DXGI_ERROR_WAS_STILL_DRAWING) { gr_pace_retry_on(&a->pace, a->swap.retry); return 0; }
            a->frame_token = false;
            frame_kick(a);                     /* what changed meanwhile */
            return 0;

        case WM_GR_DRAW:
            a->draw_posted = false;
            if (wants_frame(a) && (a->frame_token || !a->swap.waitable)) render(a);
            else frame_kick(a);
            return 0;
        case WM_ERASEBKGND:
            return 1;

        case WM_ACTIVATE:
            a->occluded = false;
            /* The focus going to one of its own floating panels leaves the app active */
            if (LOWORD(wp) == WA_INACTIVE && gr_ws_owns(&a->ws, (HWND)lp)) {
                a->active = true;
                invalidate(a, titlebar_rect(a));
                invalidate(a, statusbar_rect(a));
            }
            gr_ws_set_active(&a->ws, a->active);
            if (LOWORD(wp) == WA_INACTIVE && a->menubar.open >= 0) open_menu(a, -1, false);
            break;

        case WM_TIMER:
            if (wp == TIMER_STATS) { gr_framestat_report(); test_preview(); return 0; }
            if (wp == TIMER_WATCH) { watchdog(a); return 0; }
            if (wp == TIMER_OCCLUDED) {
                KillTimer(h, TIMER_OCCLUDED);
                a->occluded = false;
                invalidate_all(a);
                return 0;
            }
            if (wp == TIMER_STUDIO) {
                const bool fast = gr_studio_tick();
                gr_signals_tick();
                gr_sound_tick();
                gr_pictures_tick(gr_studio());
                if (fast != a->studio_fast) { a->studio_fast = fast; SetTimer(h, TIMER_STUDIO, fast ? 15 : 250, NULL); }
                return 0;
            }
            if (wp == TIMER_SAVE) {
                KillTimer(h, TIMER_SAVE);
                save_window(a);
                if (gr_settings_dirty()) gr_settings_save();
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

        case WM_SYSKEYDOWN:
            if (wp != VK_MENU && !(lp & (1 << 30)) && a->menubar.open < 0 && gr_signals_key((UINT)wp, false)) return 0;
            break;
        case WM_INPUT:
            gr_signals_input((HRAWINPUT)lp);
            break;
        case WM_GR_SIGNAL:
            gr_signals_midi(wp, lp);
            if (lp && a->tasks_panel) gr_panel_damage_all(a->tasks_panel);
            return 0;
        case WM_DEVICECHANGE:
            gr_signals_devices_changed();
            gr_devices_changed();                  /* cameras and other devices came or went */
            break;

        case WM_GR_EVENTS:
            gr_events_dispatch();
            return 0;

        case WM_GR_MEDIA:
            gr_hw_take_media(&a->hw, lp);
            gr_hw_log_media(&a->hw);
            update_status(a);
            invalidate(a, statusbar_rect(a));
            return 0;

        case WM_CLOSE:
            save_window(a);
            gr_settings_save();
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    if (msg == a->show_bus_msg && msg) { show_buses(a, (int)wp, true); return 0; }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---- Start, loop, end ---------------------------------------------------------------------------- */

static HWND make_window(HINSTANCE inst, bool* maximized) {
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = L"GreedyMain";
    if (!RegisterClassExW(&wc)) return NULL;

    *maximized = gr_set_bool("window.maximized", false);
    /* Where it was on this workstation, if that is still on one of its screens */
    RECT saved;
    if (gr_set_rect("window.rect", &saved) && MonitorFromRect(&saved, MONITOR_DEFAULTTONULL))
        return CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"Greedy", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                               saved.left, saved.top, saved.right - saved.left, saved.bottom - saved.top, NULL, NULL, inst, NULL);

    /* Otherwise on the screen the mouse is on, 1280 × 800 DIPs or 90% of it, centred */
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

int gr_app_run(HINSTANCE inst, int show, const wchar_t* workspace, int show_bus) {
    App* a = &g_app;
    memset(a, 0, sizeof *a);
    a->active = true;
    a->ui_gpu = -1;
    a->comp_ui = gr_comp_register("interface");
    a->budget_frame = gr_budget_add("Interface frame", GR_TIME_SECOND / 60, 0, a->comp_ui);
    gr_cpuacct_begin(&a->cpu_mark);
    gr_writer_start();                         /* files are written by it, never by the window's thread */
    gr_settings_open(workspace);
    gr_log("Settings workspace \"%s\"", gr_utf8(gr_settings_workspace(), (char[128]){ 0 }, 128));
    a->status_visible = gr_set_bool("view.statusbar", true);
    gr_res_init();

    gr_hw_detect(&a->hw);
    gr_hw_log(&a->hw);
    gr_jobs_start(gr_hw_workers(&a->hw));
    gr_gradepass_warm();                       /* the colour shaders compile on a worker meanwhile */
    gr_design_warm();                          /* and the design elements' */
    gr_frame_dark_menus();

    a->canvas = gr_canvas_create();
    if (!a->canvas) { MessageBoxW(NULL, L"The graphics shaders could not be prepared.", L"Greedy", MB_ICONERROR); return 1; }
    a->fonts = gr_fonts_create(gr_canvas_atlas(a->canvas));
    a->icons = gr_icons_create(gr_canvas_atlas(a->canvas));

    bool maximized = false;
    a->hwnd = make_window(inst, &maximized);
    if (!a->hwnd) { gr_log("Window   could not be made (%lu)", GetLastError()); return 1; }
    if (!gr_pace_init(&a->pace, a->hwnd, 0)) { gr_log("Window   no frame pacer (%lu)", GetLastError()); return 1; }
    gr_events_start(a->hwnd, WM_GR_EVENTS);
    gr_event_subscribe(GR_EV_LAYOUT, on_layout, a);
    gr_event_subscribe(GR_EV_COMPONENT, on_component, a);

    const GrWsHost host = { a, a->hwnd, ws_invalidate, ws_render_now, ws_relayout, ws_ui, ws_device, ws_active, ws_key };
    gr_ws_init(&a->ws, &host);
    const GrDndHost dnd = { &a->ws, a->hwnd, dnd_to_screen, dnd_panel_at };
    gr_dnd_init(&dnd);
    read_motion(a);
    register_commands(a);
    gr_menubar_init(&a->menubar, a->menus, (int)GR_COUNT(kMenuDefs));
    gr_devices_start();
    gr_signals_start(a->hwnd, WM_GR_SIGNAL, heard_signal, has_signal, a);
    gr_buses_start();
    gr_preview_start();
    gr_pictures_start();
    gr_studio_start();
    gr_sound_start();
    gr_event_subscribe(gr_studio_topic(), on_studio, a);
    SetTimer(a->hwnd, TIMER_STUDIO, 250, NULL);
    SetTimer(a->hwnd, TIMER_WATCH, 250, NULL);
    gr_hang_start(a->hwnd);
    g_gr_starve = unstarve;
    gr_framestat_add(&a->fstat, "main");
    if (gr_framestat_on()) SetTimer(a->hwnd, TIMER_STATS, 1000, NULL);
    gr_event_subscribe(gr_preview_topic(), on_preview_source, a);
    gr_event_subscribe(gr_select_topic(), on_selection, a);
    a->show_bus_msg = RegisterWindowMessageW(GR_BUS_SHOW_MSG);
    ChangeWindowMessageFilterEx(a->hwnd, a->show_bus_msg, MSGFLT_ALLOW, NULL);   /* from programs at another integrity */
    a->perf_panel = gr_perfmon_panel_create(&a->hw.gpus, perf_extra, a);
    a->io_panel = gr_io_panel_create();
    a->media_panel = gr_media_panel_create();
    if (a->io_panel) gr_ws_add(&a->ws, a->io_panel, GR_PLACE_LEFT);
    if (a->media_panel) gr_ws_add(&a->ws, a->media_panel, GR_PLACE_LEFT);
    if (a->perf_panel) gr_ws_add(&a->ws, a->perf_panel, GR_PLACE_RIGHT);
    a->preview_panel = gr_preview_panel_create();
    if (a->preview_panel) gr_ws_add(&a->ws, a->preview_panel, GR_PLACE_CENTER);
    a->props_panel = gr_props_panel_create();
    if (a->props_panel) gr_ws_add(&a->ws, a->props_panel, GR_PLACE_RIGHT);
    a->composer_panel = gr_composer_panel_create();
    if (a->composer_panel) gr_ws_add(&a->ws, a->composer_panel, GR_PLACE_BOTTOM);
    a->tasks_panel = gr_tasks_panel_create();
    if (a->tasks_panel) gr_ws_add(&a->ws, a->tasks_panel, GR_PLACE_BOTTOM);
    a->names_panel = gr_names_panel_create();
    if (a->names_panel) gr_ws_add(&a->ws, a->names_panel, GR_PLACE_FLOAT);
    a->mixer_panel = gr_mixer_panel_create();
    if (a->mixer_panel) gr_ws_add(&a->ws, a->mixer_panel, GR_PLACE_BOTTOM);
    a->audioproc_panel = gr_audioproc_panel_create();
    if (a->audioproc_panel) gr_ws_add(&a->ws, a->audioproc_panel, GR_PLACE_RIGHT);
    a->proc_panel = gr_proc_panel_create();
    if (a->proc_panel) gr_ws_add(&a->ws, a->proc_panel, GR_PLACE_FLOAT);
    const GrProcHost effects = { a, proc_open, proc_is_open };
    gr_proc_panel_host(&effects);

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
    /* started minimized (in any way, e.g. in the background without taking the focus): as asked */
    const bool minimized = show == SW_SHOWMINIMIZED || show == SW_MINIMIZE || show == SW_SHOWMINNOACTIVE;
    ShowWindow(a->hwnd, maximized && !minimized ? SW_SHOWMAXIMIZED : show);
    a->shown = true;
    gr_ws_restore(&a->ws);                     /* the panels where this workstation left them */
    /* Processors is opened by hand, for a layer */
    if (a->proc_panel && gr_ws_is_open(&a->ws, a->proc_panel)) gr_ws_open(&a->ws, a->proc_panel, false);
    relayout(a);
    render_now(a);
    gr_frame_set_cloaked(a->hwnd, false);
    if (show_bus >= 0) show_buses(a, show_bus, true);
    gr_log("Window   on screen %.1f ms after the process started", gr_clock_process_ms());

    /* Every window draws when its frame message comes (see gr_pace.h): this loop, and any loop Windows
       runs instead of it, only dispatch */
    MSG m;
    for (;;) {
        gr_cpuacct_note(&a->cpu_mark);         /* the window's thread counts its share per processor */
        /* Input first: posted messages (frames, events) come before it in Windows' order, and a steady
           stream of them must never keep the mouse and keyboard waiting */
        /* A few milliseconds of it at most, so frames and messages from other threads keep their turn
           (those are handled inside PeekMessage too) */
        const int64_t in0 = gr_clock_ticks();
        for (int i = 0; i < 256 && PeekMessageW(&m, NULL, 0, 0, PM_REMOVE | PM_QS_INPUT | PM_QS_SENDMESSAGE); ++i) {
            if (m.message == WM_QUIT) goto done;
            if (stale_move(&m)) continue;
            TranslateMessage(&m);
            const int64_t t0 = g_framestat_on ? gr_clock_ticks() : 0;
            DispatchMessageW(&m);
            if (g_framestat_on) gr_framestat_busy(gr_clock_ticks_ms(gr_clock_ticks() - t0), m.message);
            if (gr_clock_ticks_ms(gr_clock_ticks() - in0) >= 4.0) break;
        }
        const bool queued = g_framestat_on && GetQueueStatus(QS_ALLINPUT) != 0;
        const int64_t f0 = queued ? gr_clock_ticks() : 0;
        g_framestat_fetching = 1;
        const BOOL got = GetMessageW(&m, NULL, 0, 0);
        g_framestat_fetching = 0;
        if (queued) gr_framestat_fetch(gr_clock_ticks_ms(gr_clock_ticks() - f0));
        if (got <= 0) break;
        if (stale_move(&m)) continue;
        TranslateMessage(&m);
        const int64_t t0 = g_framestat_on ? gr_clock_ticks() : 0;
        DispatchMessageW(&m);
        if (g_framestat_on) gr_framestat_busy(gr_clock_ticks_ms(gr_clock_ticks() - t0), m.message);
    }
done:
    gr_hang_stop();
    if (a->frames)
        gr_log("Frames   %llu drawn, CPU %.3f ms on average, %.3f ms at most; %.1f%% of the window redrawn on average",
               (unsigned long long)a->frames, a->cpu_ms_sum / (double)a->frames, a->cpu_ms_max, a->redrawn_sum * 100.0 / (double)a->frames);
    for (int i = 0; i < 3; ++i) if (a->power[i]) UnregisterPowerSettingNotification(a->power[i]);
    gr_ws_free(&a->ws);
    gr_perfmon_panel_destroy(a->perf_panel);
    gr_io_panel_destroy(a->io_panel);
    gr_media_panel_destroy(a->media_panel);
    gr_preview_panel_destroy(a->preview_panel);
    gr_props_panel_destroy(a->props_panel);
    gr_composer_panel_destroy(a->composer_panel);
    gr_tasks_panel_destroy(a->tasks_panel);
    gr_names_panel_destroy(a->names_panel);
    gr_audioproc_panel_destroy(a->audioproc_panel);
    gr_mixer_panel_destroy(a->mixer_panel);
    gr_proc_panel_destroy(a->proc_panel);
    gr_signals_stop();
    gr_sound_stop();
    gr_studio_stop();
    gr_pictures_stop();
    gr_preview_stop();
    gr_devices_stop();
    gr_buses_stop();
    gr_jobs_stop();
    gpu_down(a);
    gr_scene_draw_free();
    gr_pace_free(&a->pace);
    gr_icons_destroy(a->icons);
    gr_fonts_destroy(a->fonts);
    gr_canvas_destroy(a->canvas);
    gr_menubar_free(&a->menubar);
    gr_events_stop();
    gr_cmd_free();
    gr_res_free();
    if (gr_settings_dirty()) gr_settings_save();
    gr_writer_stop(15000);                     /* everything queued reaches the disk before the process ends */
    gr_settings_close();
    gr_hw_free(&a->hw);
    return (int)m.wParam;
}
