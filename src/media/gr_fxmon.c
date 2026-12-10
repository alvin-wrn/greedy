#include "media/gr_fxmon.h"
#include "base/gr_clock.h"
#include "dsp/gr_dsp.h"
#include <stdlib.h>
#include <string.h>

enum { BLOCK = 512 };

struct GrFxMon {
    const GrScope* sc;
    int ch;
    double rate;
    int64_t pos;                    /* the next sample to process */
    GrStrip* strip;
    GrMeter *m_in, *m_out;
    float* in[GR_DSP_MAX_CH];
    float* out[GR_DSP_MAX_CH];
    float in_hold, out_hold;
    double last_ms;
};

GrFxMon* gr_fxmon_create(void) {
    GrFxMon* m = (GrFxMon*)calloc(1, sizeof *m);
    if (!m) return NULL;
    for (int c = 0; c < GR_DSP_MAX_CH; ++c) {
        m->in[c] = (float*)calloc(BLOCK, sizeof(float));
        m->out[c] = (float*)calloc(BLOCK, sizeof(float));
        if (!m->in[c] || !m->out[c]) { gr_fxmon_free(m); return NULL; }
    }
    m->last_ms = -1e9;
    return m;
}

static void drop(GrFxMon* m) {
    gr_strip_free(m->strip);
    gr_meter_free(m->m_in);
    gr_meter_free(m->m_out);
    m->strip = NULL;
    m->m_in = m->m_out = NULL;
}

void gr_fxmon_free(GrFxMon* m) {
    if (!m) return;
    drop(m);
    for (int c = 0; c < GR_DSP_MAX_CH; ++c) { free(m->in[c]); free(m->out[c]); }
    free(m);
}

bool gr_fxmon_run(GrFxMon* m, const GrScope* sc, const GrStripParams* p) {
    if (!m || !sc) return false;
    const int ch = GR_MIN(gr_scope_channels(sc), GR_DSP_MAX_CH);
    const double rate = gr_scope_rate(sc);
    if (sc != m->sc || ch != m->ch || rate != m->rate || !m->strip) {
        /* Another source, or its format changed: a strip of its shape, starting from now */
        drop(m);
        m->sc = sc;
        m->ch = ch;
        m->rate = rate;
        if (ch < 1 || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return false;
        m->strip = gr_strip_create(rate, ch);
        m->m_in = gr_meter_create(rate, ch);
        m->m_out = gr_meter_create(rate, ch);
        if (!m->strip || !m->m_in || !m->m_out) { drop(m); return false; }
        m->pos = gr_scope_written(sc);
    }
    gr_strip_set(m->strip, p);
    const int64_t w = gr_scope_written(sc);
    /* It runs on the window's thread while the scope is held: never more than a few milliseconds of work.
       Far behind (the window was hidden, a file arrived whole, frames were slow): from half a second ago
       (what momentary loudness needs, under a millisecond of work); and past the time budget the rest
       waits for the next frame (the meters only watch). */
    if (w - m->pos > (int64_t)rate) m->pos = w - (int64_t)(rate * 0.5);
    if (m->pos > w) m->pos = w;
    bool any = false;
    const double t0 = gr_clock_ms();
    while (m->pos < w && gr_clock_ms() - t0 < 3.0) {
        const int n = (int)GR_MIN((int64_t)BLOCK, w - m->pos);
        int got = n;
        for (int c = 0; c < ch; ++c) got = GR_MIN(got, gr_scope_read(sc, c, m->pos, m->in[c], n));
        if (got <= 0) { m->pos = w; break; }
        gr_strip_process(m->strip, (const float* const*)m->in, m->out, got);
        gr_meter_process(m->m_in, (const float* const*)m->in, got);
        gr_meter_process(m->m_out, (const float* const*)m->out, got);
        for (int c = 0; c < ch; ++c)
            for (int i = 0; i < got; ++i) {
                const float a = fabsf(m->in[c][i]), b = fabsf(m->out[c][i]);
                if (a > m->in_hold) m->in_hold = a;
                if (b > m->out_hold) m->out_hold = b;
            }
        m->pos += got;
        any = true;
    }
    if (any) m->last_ms = gr_clock_ms();
    return any;
}

void gr_fxmon_read(GrFxMon* m, GrFxMonRead* r) {
    memset(r, 0, sizeof *r);
    r->in_peak_db = r->out_peak_db = GR_DSP_FLOOR_DB;
    if (!m || !m->strip) return;
    r->live = gr_clock_ms() - m->last_ms < 500.0;
    r->channels = m->ch;
    r->rate = m->rate;
    gr_strip_meters(m->strip, &r->strip);
    r->in_peak_db = gr_gain_to_db(m->in_hold);
    r->out_peak_db = gr_gain_to_db(m->out_hold);
    m->in_hold = m->out_hold = 0.0f;
    gr_meter_read(m->m_in, &r->in);
    gr_meter_read(m->m_out, &r->out);
    r->latency = gr_strip_latency(m->strip);
}

void gr_fxmon_reset(GrFxMon* m) { if (m && m->m_in) { gr_meter_reset(m->m_in); gr_meter_reset(m->m_out); } }
void gr_fxmon_learn(GrFxMon* m, float seconds) { if (m && m->strip) gr_strip_learn(m->strip, seconds); }
GrStrip* gr_fxmon_strip(GrFxMon* m) { return m ? m->strip : NULL; }
