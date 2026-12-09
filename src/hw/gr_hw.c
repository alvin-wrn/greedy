#include "hw/gr_hw.h"
#include "base/gr_clock.h"
#include "base/gr_jobs.h"
#include "base/gr_log.h"
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void gr_hw_detect(GrHw* hw) {
    double t = gr_clock_ms();
    gr_cpu_detect(&hw->cpu);
    hw->ms_cpu = gr_clock_ms() - t; t = gr_clock_ms();
    gr_system_detect(&hw->sys);
    hw->ms_sys = gr_clock_ms() - t; t = gr_clock_ms();
    gr_gpu_detect(&hw->gpus);
    hw->ms_gpus = gr_clock_ms() - t; t = gr_clock_ms();
    gr_display_detect(&hw->displays, &hw->gpus);
    hw->ms_displays = gr_clock_ms() - t;
}

void gr_hw_free(GrHw* hw) {
    gr_gpu_free(&hw->gpus);
    gr_display_free(&hw->displays);
    gr_media_free(&hw->media);
}

void gr_hw_refresh_displays(GrHw* hw) { gr_display_detect(&hw->displays, &hw->gpus); }
void gr_hw_refresh_power(GrHw* hw)    { gr_system_power(&hw->sys); }

typedef struct MediaJob {
    GrGpuList gpus;                 /* its own copy: the window may detect again meanwhile */
    GrMedia   media;
    HWND      notify;
    UINT      msg;
} MediaJob;

static void media_job(void* p) {
    MediaJob* j = (MediaJob*)p;
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    gr_media_detect(&j->media, &j->gpus);
    if (SUCCEEDED(co)) CoUninitialize();
    if (!PostMessageW(j->notify, j->msg, 0, (LPARAM)j)) {        /* the window is gone */
        gr_media_free(&j->media);
        gr_gpu_free(&j->gpus);
        free(j);
    }
}

bool gr_hw_need_media(GrHw* hw, HWND notify, UINT msg) {
    if (hw->media_ready || hw->media_pending) return true;
    MediaJob* j = (MediaJob*)calloc(1, sizeof *j);
    if (!j) return false;
    j->notify = notify;
    j->msg = msg;
    j->gpus = hw->gpus;
    j->gpus.gpu = (GrGpu*)malloc((size_t)(hw->gpus.count ? hw->gpus.count : 1) * sizeof(GrGpu));
    if (!j->gpus.gpu) { free(j); return false; }
    memcpy(j->gpus.gpu, hw->gpus.gpu, (size_t)hw->gpus.count * sizeof(GrGpu));
    if (!gr_jobs_run(media_job, j)) { free(j->gpus.gpu); free(j); return false; }
    hw->media_pending = true;
    return true;
}

void gr_hw_take_media(GrHw* hw, LPARAM result) {
    MediaJob* j = (MediaJob*)result;
    if (!j) return;
    gr_media_free(&hw->media);
    hw->media = j->media;                /* the GPU indices match: the list is the same */
    hw->media_ready = true;
    hw->media_pending = false;
    for (int k = 0; hw->media.level && k < hw->media.gpu_count && k < hw->gpus.count; ++k) hw->gpus.gpu[k].level = hw->media.level[k];
    gr_gpu_free(&j->gpus);
    free(j);
}

int gr_hw_gpu_for_monitor(const GrHw* hw, HMONITOR m) {
    int k = gr_display_find(&hw->displays, m);
    if (k >= 0 && hw->displays.d[k].gpu >= 0) return hw->displays.d[k].gpu;
    if (hw->gpus.low_power >= 0) return hw->gpus.low_power;
    return hw->gpus.high_perf;
}

int gr_hw_gpu_for_compute(const GrHw* hw) { return hw->gpus.high_perf; }

int gr_hw_workers(const GrHw* hw) {
    int n = hw->cpu.perf_threads - 1;
    return n < 1 ? 1 : n;
}

static const char* gpu_label(const GrHw* hw, int k, char* buf, int cap) {
    if (k < 0 || k >= hw->gpus.count) return "an unknown card";
    return gr_utf8(hw->gpus.gpu[k].name, buf, cap);
}

void gr_hw_log(const GrHw* hw) {
    const GrCpu* c = &hw->cpu;
    gr_log("CPU      %s (%s, family %u model %u)", c->brand, c->vendor, c->family, c->model);
    if (c->eff_cores)
        gr_log("         %d cores (%d performance, %d efficiency), %d threads", c->cores, c->perf_cores, c->eff_cores, c->logical);
    else
        gr_log("         %d cores, %d threads", c->cores, c->logical);
    gr_log("         L1d %u KB, L2 %u KB per core, L3 %u KB, line %u B; %d package(s), %d NUMA node(s), %d group(s)",
           c->l1d_kb, c->l2_kb, c->l3_kb, c->line, c->packages, c->numa_nodes, c->groups);
    gr_log("         widest SIMD %s; AVX %d AVX2 %d FMA %d F16C %d BMI2 %d AES %d SHA %d AVX-512F %d BW %d VL %d VNNI %d AVX-VNNI %d",
           gr_simd_name(c->simd), c->avx, c->avx2, c->fma, c->f16c, c->bmi2, c->aes, c->sha,
           c->avx512f, c->avx512bw, c->avx512vl, c->avx512vnni, c->avxvnni);

    const GrSystem* s = &hw->sys;
    gr_log("Memory   %.1f GB, %.1f GB free; page %u B; large pages %s",
           (double)s->ram_total / 1073741824.0, (double)s->ram_free / 1073741824.0, s->page, s->large_page ? "possible" : "no");
    gr_log("Windows  %u.%u build %u", s->os_major, s->os_minor, s->os_build);
    gr_log("Power    %s%s%s", s->on_ac ? "mains" : "battery", s->battery ? "" : " (no battery)", s->saver ? ", battery saver on" : "");

    char nb[256];
    for (int k = 0; k < hw->gpus.count; ++k) {
        const GrGpu* g = &hw->gpus.gpu[k];
        gr_log("GPU %d    %s · %s %s · %.1f GB own, %.1f GB shared · speed rank %d, power rank %d",
               k, gr_utf8(g->name, nb, sizeof nb), gr_gpu_vendor(g->vendor), g->kind == GR_GPU_INTEGRATED ? "integrated" : "discrete",
               (double)g->vram / 1073741824.0, (double)g->shared / 1073741824.0, g->perf_rank, g->power_rank);
    }
    if (!hw->gpus.count) gr_log("GPU      none usable: software rendering");

    for (int i = 0; i < hw->displays.count; ++i) {
        const GrDisplay* d = &hw->displays.d[i];
        char nm[128], gb[256];
        char hdr[96];
        if (d->hdr) snprintf(hdr, sizeof hdr, "HDR %d-bit, peak %.0f nits, SDR white %.0f nits", d->bits, d->max_nits, d->sdr_white_nits);
        else        snprintf(hdr, sizeof hdr, "SDR %d-bit", d->bits);
        gr_log("Screen %d %s · %ldx%ld @ %.3f Hz · %u dpi (%u%%) · %s · on %s%s", i, gr_utf8(d->name, nm, sizeof nm),
               d->rect.right - d->rect.left, d->rect.bottom - d->rect.top, d->refresh_hz, d->dpi, d->dpi * 100u / 96u,
               hdr, gpu_label(hw, d->gpu, gb, sizeof gb), d->primary ? " · primary" : "");
    }
    gr_log("Detect   processor %.2f ms, system %.2f ms, cards %.2f ms, screens %.2f ms",
           hw->ms_cpu, hw->ms_sys, hw->ms_gpus, hw->ms_displays);
}

void gr_hw_log_media(const GrHw* hw) {
    const GrMedia* m = &hw->media;
    char nb[192], gb[256];
    for (int i = 0; i < m->enc_count; ++i)
        gr_log("Encoder  %s · %s · on %s", gr_codec_name(m->enc[i].codec), gr_utf8(m->enc[i].name, nb, sizeof nb),
               gpu_label(hw, m->enc[i].gpu, gb, sizeof gb));
    if (!m->enc_count) gr_log("Encoder  no hardware video encoders");
    for (int g = 0; g < m->gpu_count && g < hw->gpus.count; ++g) {
        uint32_t d = m->decode[g];
        gr_log("Decoder  %s · D3D %s · H.264 %d, HEVC %d, HEVC 10-bit %d, VP9 %d, VP9 10-bit %d, AV1 %d", gpu_label(hw, g, gb, sizeof gb),
               gr_gpu_level(hw->gpus.gpu[g].level),
               !!(d & GR_DEC_H264), !!(d & GR_DEC_HEVC), !!(d & GR_DEC_HEVC10), !!(d & GR_DEC_VP9), !!(d & GR_DEC_VP9_10), !!(d & GR_DEC_AV1));
    }
    gr_log("Detect   video hardware %.1f ms (on a worker)", m->ms);
}
