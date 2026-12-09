#include "ui/gr_perfmon.h"
#include "base/gr_budget.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_jobs.h"
#include "ui/gr_widgets.h"
#include <stdio.h>
#include <wchar.h>

/* Every section reads the same way: the measure big, its scale small after it, Greedy's share at the
   right, and below it a graph where Greedy's part is solid and the rest of the system seen through. */

static const wchar_t* greedy_pct(wchar_t* out, int cap, double pct) {
    wchar_t p[32];
    gr_fmt_pct(p, GR_COUNT(p), pct);
    swprintf(out, (size_t)cap, L"Greedy %ls", p);
    return out;
}

static float processor(GrUi* ui, float x, float y, float w, const GrPerfView* v) {
    wchar_t a[64], b[64];
    y = gr_section(ui, x, y, w, L"PROCESSOR");
    swprintf(a, GR_COUNT(a), L"%.0f%%", v->cpu);
    y = gr_big_value(ui, x, y, w, a, L"in use", greedy_pct(b, GR_COUNT(b), v->cpu_self));
    const float gh = gr_px(ui, 52.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_CPU), gr_perf_series(v, GR_PERF_S_CPU_SELF),
             v->history, GR_PERF_HISTORY, 100.0f);
    y += gh + gr_px(ui, 8.0f);

    /* Every logical processor as a small column: how evenly the load is spread, and Greedy's part of
       each. No text in them, so they may be narrow; they wrap only when even that doesn't fit. */
    if (v->core_count > 0) {
        const float gap = gr_px(ui, 2.0f), cell_h = gr_px(ui, 24.0f);
        const float min_w = fmaxf(2.0f, gr_px(ui, 3.0f));
        int cols = (int)((w + gap) / (min_w + gap));
        cols = GR_CLAMP(cols, 1, v->core_count);
        const int rows = (v->core_count + cols - 1) / cols;
        cols = (v->core_count + rows - 1) / rows;            /* rows as even as they can be */
        const float cw = (w - gap * (float)(cols - 1)) / (float)cols;
        const float rad = fminf(gr_px(ui, 2.0f), cw * 0.25f);
        for (int i = 0; i < v->core_count; ++i) {
            const int r = i / cols, c = i % cols;
            const float cx = roundf(x + (cw + gap) * (float)c), cy = y + (cell_h + gap) * (float)r;
            const GrRectF cell = { cx, cy, fmaxf(1.0f, roundf(x + (cw + gap) * (float)c + cw) - cx), cell_h };
            if (!gr_canvas_visible(ui->canvas, cell)) continue;
            gr_canvas_rect(ui->canvas, cell, GR_C_TRACK, rad);
            const float th = roundf(cell_h * GR_CLAMP(v->cores[i] / 100.0f, 0.0f, 1.0f));
            const float gh = fminf(th, roundf(cell_h * GR_CLAMP(v->cores_self[i] / 100.0f, 0.0f, 1.0f)));
            if (th - gh >= 1.0f) gr_canvas_rect(ui->canvas, (GrRectF){ cell.x, cell.y + cell_h - th, cell.w, th - gh }, GR_C_OTHERS, 0.0f);
            if (gh >= 1.0f)      gr_canvas_rect(ui->canvas, (GrRectF){ cell.x, cell.y + cell_h - gh, cell.w, gh }, GR_C_GREEDY, 0.0f);
        }
        y += (cell_h + gap) * (float)rows + gr_px(ui, 2.0f);
        swprintf(a, GR_COUNT(a), L"%d", v->core_count);
        y = gr_row(ui, x, y, w, L"Logical processors", a);
    }
    return y;
}

static float memory(GrUi* ui, float x, float y, float w, const GrPerfView* v) {
    wchar_t a[64], b[64], c[96], g[64];
    y = gr_section(ui, x, y, w, L"MEMORY");
    const double total = (double)v->mem_total;
    gr_fmt_size_in(a, GR_COUNT(a), (double)v->mem_used, total);
    const wchar_t* unit = gr_fmt_size_in(b, GR_COUNT(b), total, total);
    swprintf(c, GR_COUNT(c), L"/ %ls %ls \x00B7 %.0f%%", b, unit, total > 0.0 ? (double)v->mem_used * 100.0 / total : 0.0);
    y = gr_big_value(ui, x, y, w, a, c, greedy_pct(g, GR_COUNT(g), total > 0.0 ? (double)v->self_working_set * 100.0 / total : 0.0));
    const float gh = gr_px(ui, 36.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_MEM), gr_perf_series(v, GR_PERF_S_MEM_SELF),
             v->history, GR_PERF_HISTORY, 100.0f);
    y += gh + gr_px(ui, 6.0f);
    gr_fmt_bytes(a, GR_COUNT(a), (double)v->commit_used);
    gr_fmt_bytes(b, GR_COUNT(b), (double)v->commit_limit);
    swprintf(c, GR_COUNT(c), L"%ls / %ls", a, b);
    y = gr_row(ui, x, y, w, L"Committed", c);
    gr_fmt_bytes(a, GR_COUNT(a), (double)v->self_working_set);
    gr_fmt_bytes(b, GR_COUNT(b), (double)v->self_private);
    swprintf(c, GR_COUNT(c), L"%ls \x00B7 %ls private", a, b);
    y = gr_row(ui, x, y, w, L"Greedy", c);
    return y;
}

static float graphics(GrUi* ui, float x, float y, float w, const GrPerfView* v, const GrGpuList* gpus, int g, const GrPerfmonExtra* e) {
    wchar_t a[160], b[64], c[96];
    const GrPerfGpu* p = &v->gpus[g];
    const GrGpu* info = g < gpus->count ? &gpus->gpu[g] : NULL;
    y = gr_section(ui, x, y, w, L"GRAPHICS");
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    const float nh = gr_px(ui, 18.0f);
    if (f && info && gr_canvas_visible(ui->canvas, (GrRectF){ x, y, w, nh })) {
        const wchar_t* role = g == e->ui_gpu && g == e->compute_gpu ? L"UI \x00B7 compute" : g == e->ui_gpu ? L"UI" : g == e->compute_gpu ? L"Compute" : L"";
        GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
        const float rw = small && role[0] ? gr_font_width(small, role, -1) : 0.0f;
        const float base = roundf(y + nh * 0.5f + gr_font_cap(f) * 0.5f);
        gr_text(ui->canvas, f, x, base, info->name, GR_C_TEXT, w - rw - gr_px(ui, 10.0f));
        if (small && role[0]) gr_text(ui->canvas, small, roundf(x + w - rw), base, role, GR_C_TEXT_DIM, 0.0f);
    }
    y += nh;
    swprintf(a, GR_COUNT(a), L"%.0f%%", p->util);
    y = gr_big_value(ui, x, y, w, a, L"busiest engine", greedy_pct(b, GR_COUNT(b), GR_MIN(p->util_self, p->util)));
    const float gh = gr_px(ui, 44.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_GPU(g)), gr_perf_series(v, GR_PERF_S_GPU_SELF(g)),
             v->history, GR_PERF_HISTORY, 100.0f);
    y += gh + gr_px(ui, 6.0f);
    if (info && info->vram) {
        gr_fmt_bytes(a, GR_COUNT(a), (double)p->dedicated);
        gr_fmt_bytes(b, GR_COUNT(b), (double)info->vram);
        swprintf(c, GR_COUNT(c), L"%ls / %ls", a, b);
        y = gr_row(ui, x, y, w, L"Dedicated memory", c);
        const double vram = (double)info->vram;
        gr_meter(ui, (GrRectF){ x, y, w, gr_px(ui, 4.0f) }, (float)((double)p->dedicated / vram),
                 (float)((double)GR_MIN(p->self_dedicated, p->dedicated) / vram));
        y += gr_px(ui, 8.0f);
    }
    gr_fmt_bytes(a, GR_COUNT(a), (double)p->shared);
    y = gr_row(ui, x, y, w, L"Shared memory", a);
    gr_fmt_bytes(a, GR_COUNT(a), (double)p->self_dedicated);
    y = gr_row(ui, x, y, w, L"Greedy", a);
    return y;
}

static float disks(GrUi* ui, float x, float y, float w, const GrPerfView* v) {
    wchar_t a[64], b[64], c[128], g[64];
    y = gr_section(ui, x, y, w, L"DISK");
    const double all = v->disk_read + v->disk_write;
    const wchar_t* unit = gr_fmt_rate_num(a, GR_COUNT(a), all);
    swprintf(c, GR_COUNT(c), L"%ls \x00B7 all disks", unit);
    /* Greedy's counters include reads the cache served, which never reach a disk: its share is capped */
    const double mine = GR_MIN(v->self_read + v->self_write, all);
    y = gr_big_value(ui, x, y, w, a, c, greedy_pct(g, GR_COUNT(g), all > 0.0 ? mine * 100.0 / all : 0.0));
    const float gh = gr_px(ui, 36.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_DISK), gr_perf_series(v, GR_PERF_S_DISK_SELF),
             v->history, GR_PERF_HISTORY, 0.0f);
    y += gh + gr_px(ui, 6.0f);
    gr_fmt_rate(a, GR_COUNT(a), v->disk_read);
    gr_fmt_rate(b, GR_COUNT(b), v->disk_write);
    swprintf(c, GR_COUNT(c), L"%ls \x00B7 %ls", a, b);
    y = gr_row(ui, x, y, w, L"Read \x00B7 write", c);
    gr_fmt_rate(a, GR_COUNT(a), v->self_read);
    gr_fmt_rate(b, GR_COUNT(b), v->self_write);
    swprintf(c, GR_COUNT(c), L"%ls \x00B7 %ls", a, b);
    y = gr_row(ui, x, y, w, L"Greedy", c);
    return y;
}

static float greedy(GrUi* ui, float x, float y, float w, const GrPerfView* v, const GrPerfmonExtra* e) {
    wchar_t a[96];
    y = gr_section(ui, x, y, w, L"GREEDY");
    swprintf(a, GR_COUNT(a), L"%d busy of %d \x00B7 %llu queued", e->busy, e->workers, (unsigned long long)e->pending);
    y = gr_row(ui, x, y, w, L"Workers", a);
    /* How much of Greedy's processor time its own threads account for in the per-processor view;
       the rest is the graphics driver's and Windows' threads working for it */
    if (v->cpu_self >= 0.05f) swprintf(a, GR_COUNT(a), L"%.0f%% of Greedy's time", v->self_seen * 100.0);
    else                      swprintf(a, GR_COUNT(a), L"\x2013");
    y = gr_row(ui, x, y, w, L"Seen per processor", a);
    swprintf(a, GR_COUNT(a), L"%u", v->self_handles);
    y = gr_row(ui, x, y, w, L"Handles", a);
    swprintf(a, GR_COUNT(a), e->redrawn < 0.095 ? L"%.2f ms CPU \x00B7 %.1f%% redrawn" : L"%.2f ms CPU \x00B7 %.0f%% redrawn", e->frame_ms, e->redrawn * 100.0);
    y = gr_row(ui, x, y, w, L"Last frame", a);
    swprintf(a, GR_COUNT(a), L"%llu drawn \x00B7 %llu culled", (unsigned long long)e->shapes, (unsigned long long)e->culled);
    y = gr_row(ui, x, y, w, L"Shapes", a);
    swprintf(a, GR_COUNT(a), L"%.1f ms per sample", v->cost_ms);
    y = gr_row(ui, x, y, w, L"This monitor", a);
    return y;
}

/* Work that must finish on time: load against its period, and the deadlines it missed. A miss is a
   glitch someone hears or sees, so it shows in the warning colour, never averaged away. */
static float deadlines(GrUi* ui, float x, float y, float w, const GrPerfmonExtra* e) {
    wchar_t a[128];
    y = gr_section(ui, x, y, w, L"DEADLINES");
    if (!e->budget_count) return gr_row(ui, x, y, w, L"No timed work yet", L"");
    for (int i = 0; i < e->budget_count; ++i) {
        const GrBudgetStats* b = &e->budgets[i];
        wchar_t name[48];
        MultiByteToWideChar(CP_UTF8, 0, b->name, -1, name, GR_COUNT(name));
        swprintf(a, GR_COUNT(a), L"%.0f%% avg \x00B7 %.0f%% p99 \x00B7 %llu missed", b->load_avg * 100.0, b->load_p99 * 100.0, (unsigned long long)b->misses);
        y = gr_row(ui, x, y, w, name, a);
        /* The load as a meter against the period; the part beyond the allowed share in the warning colour */
        const GrRectF m = { x, y, w, gr_px(ui, 4.0f) };
        if (gr_canvas_visible(ui->canvas, m)) {
            gr_canvas_rect(ui->canvas, m, GR_C_TRACK, m.h * 0.5f);
            const float lw = roundf(w * (float)GR_CLAMP(b->load_avg, 0.0, 1.0));
            if (lw >= 1.0f) gr_canvas_rect(ui->canvas, (GrRectF){ x, y, lw, m.h }, b->misses_recent ? GR_C_WARN : GR_C_GREEDY, m.h * 0.5f);
            const float p99 = roundf(w * (float)GR_CLAMP(b->load_p99, 0.0, 1.0));
            if (p99 > lw) gr_canvas_rect(ui->canvas, (GrRectF){ x + lw, y, p99 - lw, m.h }, GR_C_OTHERS, 0.0f);
        }
        y += gr_px(ui, 8.0f);
    }
    return y;
}

static float scheduler(GrUi* ui, float x, float y, float w) {
    static const wchar_t* const names[GR_PRIO_COUNT] = { L"Critical", L"Normal", L"Background" };
    wchar_t a[128];
    y = gr_section(ui, x, y, w, L"SCHEDULER");
    for (int c = 0; c < GR_PRIO_COUNT; ++c) {
        GrJobStats s;
        gr_jobs_stats((GrPrio)c, &s);
        swprintf(a, GR_COUNT(a), L"%d running \x00B7 %llu queued \x00B7 wait %.2f ms max", s.running, (unsigned long long)s.pending, s.wait_max_ms);
        y = gr_row(ui, x, y, w, names[c], a);
    }
    return y;
}

static float incidents(GrUi* ui, float x, float y, float w) {
    wchar_t a[128];
    y = gr_section(ui, x, y, w, L"INCIDENTS");
    swprintf(a, GR_COUNT(a), L"%llu faults \x00B7 %llu errors \x00B7 %llu warnings", (unsigned long long)gr_incident_total(GR_INC_FAULT),
             (unsigned long long)gr_incident_total(GR_INC_ERROR), (unsigned long long)gr_incident_total(GR_INC_WARN));
    y = gr_row(ui, x, y, w, L"This session", a);
    /* Components stopped by a fault: the rest of Greedy goes on without them */
    for (int c = 1; c < gr_comp_count(); ++c) {
        const GrCompInfo ci = gr_comp_info(c);
        if (ci.state != GR_COMP_FAULTED) continue;
        wchar_t name[40];
        MultiByteToWideChar(CP_UTF8, 0, ci.name, -1, name, GR_COUNT(name));
        swprintf(a, GR_COUNT(a), L"stopped after %u fault%ls", ci.faults, ci.faults == 1 ? L"" : L"s");
        y = gr_row(ui, x, y, w, name, a);
    }
    GrIncident last[3];
    const int n = gr_incident_recent(last, 3);
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
    for (int i = 0; i < n && f; ++i) {
        if (last[i].level < GR_INC_WARN) continue;
        const float lh = gr_px(ui, 18.0f);
        if (gr_canvas_visible(ui->canvas, (GrRectF){ x, y, w, lh })) {
            wchar_t t[440];
            MultiByteToWideChar(CP_UTF8, 0, last[i].text, -1, t, GR_COUNT(t));
            gr_text(ui->canvas, f, x, roundf(y + lh * 0.5f + gr_font_cap(f) * 0.5f), t, last[i].level >= GR_INC_ERROR ? GR_C_WARN : GR_C_TEXT_DIM, w);
        }
        y += lh;
    }
    return y;
}

float gr_perfmon_draw(GrUi* ui, GrRectF body, float scroll, const GrPerfView* v, const GrGpuList* gpus, const GrPerfmonExtra* e) {
    const float pad = gr_px(ui, 14.0f);
    const float x = body.x + pad, w = body.w - pad * 2.0f;
    const float top = body.y - scroll + gr_px(ui, 8.0f);
    float y = top;
    if (!v || !v->samples) {
        GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
        if (f) gr_text(ui->canvas, f, x, y + gr_px(ui, 20.0f), L"Measuring\x2026", GR_C_TEXT_FAINT, w);
        return gr_px(ui, 40.0f);
    }
    /* Sections read best between COL_MIN and COL_MAX wide: wider, graphs and the processors' columns only
       stretch (and get harder to read). So the width is shared in columns of at least COL_MIN, filled in
       reading order row by row; each row as tall as its tallest section. Narrow, it is one column. */
    enum { S_PROCESSOR, S_MEMORY, S_GRAPHICS, S_DISK, S_GREEDY, S_DEADLINES, S_SCHEDULER, S_INCIDENTS };
    int order[16], count = 0;
    order[count++] = S_PROCESSOR;
    order[count++] = S_MEMORY;
    for (int g = 0; g < v->gpu_count && count < 9; ++g) order[count++] = S_GRAPHICS | (g << 8);
    order[count++] = S_DISK;
    order[count++] = S_GREEDY;
    order[count++] = S_DEADLINES;
    order[count++] = S_SCHEDULER;
    order[count++] = S_INCIDENTS;
    const float gap = gr_px(ui, 14.0f), col_gap = gr_px(ui, 28.0f);
    const float col_min = gr_px(ui, 330.0f), col_max = gr_px(ui, 640.0f);
    const int cols = GR_CLAMP((int)((w + col_gap) / (col_min + col_gap)), 1, count);
    const float cw = cols == 1 ? w : fminf(col_max, floorf((w - col_gap * (float)(cols - 1)) / (float)cols));
    for (int i = 0; i < count; i += cols) {
        float bottom = y;
        for (int k = 0; k < cols && i + k < count; ++k) {
            const float cx = roundf(x + (cw + col_gap) * (float)k);
            float end = y;
            const int s = order[i + k];
            switch (s & 0xFF) {
                case S_PROCESSOR: end = processor(ui, cx, y, cw, v); break;
                case S_MEMORY:    end = memory(ui, cx, y, cw, v); break;
                case S_GRAPHICS:  end = graphics(ui, cx, y, cw, v, gpus, s >> 8, e); break;
                case S_DISK:      end = disks(ui, cx, y, cw, v); break;
                case S_GREEDY:    end = greedy(ui, cx, y, cw, v, e); break;
                case S_DEADLINES: end = deadlines(ui, cx, y, cw, e); break;
                case S_SCHEDULER: end = scheduler(ui, cx, y, cw); break;
                default:          end = incidents(ui, cx, y, cw); break;
            }
            bottom = fmaxf(bottom, end);
        }
        y = bottom + gap;
    }
    return y - top + gr_px(ui, 8.0f);
}
