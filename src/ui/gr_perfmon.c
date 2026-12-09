#include "ui/gr_perfmon.h"
#include "ui/gr_widgets.h"
#include <stdio.h>
#include <wchar.h>

static float processor(GrUi* ui, float x, float y, float w, const GrPerfView* v) {
    wchar_t a[64], b[64];
    y = gr_section(ui, x, y, w, L"PROCESSOR");
    swprintf(a, GR_COUNT(a), L"%.0f%%", v->cpu);
    swprintf(b, GR_COUNT(b), L"Greedy %.1f%%", v->cpu_self);
    y = gr_big_value(ui, x, y, w, a, L"in use", b);
    const float gh = gr_px(ui, 52.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_CPU), v->history, GR_PERF_HISTORY, 100.0f,
             GR_C_ACCENT_FILL, GR_C_ACCENT, gr_perf_series(v, GR_PERF_S_CPU_SELF), GR_C_SELF);
    y += gh + gr_px(ui, 8.0f);

    /* Every logical processor as a small vertical meter, wrapped into rows */
    if (v->core_count > 0) {
        const float gap = gr_px(ui, 3.0f), cell_h = gr_px(ui, 26.0f);
        const float min_w = gr_px(ui, 12.0f);
        int cols = (int)((w + gap) / (min_w + gap));
        cols = GR_CLAMP(cols, 1, v->core_count);
        const int rows = (v->core_count + cols - 1) / cols;
        const float cw = (w - gap * (float)(cols - 1)) / (float)cols;
        for (int i = 0; i < v->core_count; ++i) {
            const int r = i / cols, c = i % cols;
            const float cx = roundf(x + (cw + gap) * (float)c), cy = y + (cell_h + gap) * (float)r;
            const GrRectF cell = { cx, cy, roundf(x + (cw + gap) * (float)c + cw) - cx, cell_h };
            if (!gr_canvas_visible(ui->canvas, cell)) continue;
            gr_canvas_rect(ui->canvas, cell, GR_C_TRACK, gr_px(ui, 2.0f));
            const float fh = roundf(cell_h * GR_CLAMP(v->cores[i] / 100.0f, 0.0f, 1.0f));
            if (fh >= 1.0f)
                gr_canvas_rect(ui->canvas, (GrRectF){ cell.x, cell.y + cell_h - fh, cell.w, fh },
                               gr_color_mix(GR_C_ACCENT, GR_C_ACCENT_HI, v->cores[i] / 100.0f), gr_px(ui, 2.0f));
        }
        y += (cell_h + gap) * (float)rows + gr_px(ui, 2.0f);
        swprintf(a, GR_COUNT(a), L"%d", v->core_count);
        y = gr_row(ui, x, y, w, L"Logical processors", a);
    }
    return y;
}

static float memory(GrUi* ui, float x, float y, float w, const GrPerfView* v) {
    wchar_t a[64], b[64], c[96];
    y = gr_section(ui, x, y, w, L"MEMORY");
    gr_fmt_bytes(a, GR_COUNT(a), (double)v->mem_used);
    gr_fmt_bytes(b, GR_COUNT(b), (double)v->mem_total);
    swprintf(c, GR_COUNT(c), L"of %ls", b);
    wchar_t pct[32];
    swprintf(pct, GR_COUNT(pct), L"%.0f%%", v->mem_total ? (double)v->mem_used * 100.0 / (double)v->mem_total : 0.0);
    y = gr_big_value(ui, x, y, w, a, c, pct);
    const float gh = gr_px(ui, 36.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_MEM), v->history, GR_PERF_HISTORY, 100.0f,
             GR_C_ACCENT_FILL, GR_C_ACCENT, NULL, 0);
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
        if (small && role[0]) gr_text(ui->canvas, small, roundf(x + w - rw), base, role, GR_C_ACCENT_HI, 0.0f);
    }
    y += nh;
    swprintf(a, GR_COUNT(a), L"%.0f%%", p->util);
    swprintf(b, GR_COUNT(b), L"Greedy %.1f%%", p->util_self);
    y = gr_big_value(ui, x, y, w, a, L"busiest engine", b);
    const float gh = gr_px(ui, 44.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_GPU0 + g), v->history, GR_PERF_HISTORY, 100.0f,
             GR_C_ACCENT_FILL, GR_C_ACCENT, NULL, 0);
    y += gh + gr_px(ui, 6.0f);
    if (info && info->vram) {
        gr_fmt_bytes(a, GR_COUNT(a), (double)p->dedicated);
        gr_fmt_bytes(b, GR_COUNT(b), (double)info->vram);
        swprintf(c, GR_COUNT(c), L"%ls / %ls", a, b);
        y = gr_row(ui, x, y, w, L"Dedicated memory", c);
        gr_meter(ui, (GrRectF){ x, y, w, gr_px(ui, 4.0f) }, (float)((double)p->dedicated / (double)info->vram), GR_C_ACCENT);
        y += gr_px(ui, 8.0f);
    }
    gr_fmt_bytes(a, GR_COUNT(a), (double)p->shared);
    y = gr_row(ui, x, y, w, L"Shared memory", a);
    gr_fmt_bytes(a, GR_COUNT(a), (double)p->self_dedicated);
    y = gr_row(ui, x, y, w, L"Greedy", a);
    return y;
}

static float disks(GrUi* ui, float x, float y, float w, const GrPerfView* v) {
    wchar_t a[64], b[64], c[128];
    y = gr_section(ui, x, y, w, L"DISK");
    gr_fmt_rate(a, GR_COUNT(a), v->disk_read + v->disk_write);
    y = gr_big_value(ui, x, y, w, a, L"all disks", NULL);
    const float gh = gr_px(ui, 36.0f);
    gr_graph(ui, (GrRectF){ x, y, w, gh }, gr_perf_series(v, GR_PERF_S_DISK), v->history, GR_PERF_HISTORY, 0.0f,
             GR_C_ACCENT_FILL, GR_C_ACCENT, NULL, 0);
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
