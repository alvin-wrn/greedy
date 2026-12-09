#include "ui/gr_perfmon.h"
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
    const float gap = gr_px(ui, 14.0f);
    y = processor(ui, x, y, w, v) + gap;
    y = memory(ui, x, y, w, v) + gap;
    for (int g = 0; g < v->gpu_count; ++g) y = graphics(ui, x, y, w, v, gpus, g, e) + gap;
    y = disks(ui, x, y, w, v) + gap;
    y = greedy(ui, x, y, w, v, e) + gap;
    return y - top + gr_px(ui, 8.0f);
}
