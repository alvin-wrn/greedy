#include "dsp/gr_denoise.h"
#include "dsp/gr_fft.h"
#include <float.h>
#include <stdlib.h>
#include <string.h>

#define MAXH        40          /* hum harmonics */
#define SUBWIN      8           /* minimum statistics: sub-windows */
#define MS_WINDOW_S 1.5         /* ... spanning this long */
#define MS_SMOOTH_MS 60.0f      /* the power smoothing the minimum is taken of */
/* The minimum of the smoothed power under-reads the mean: measured on stationary white noise with these
   windows and frames (tools/gr_dsptest.c prints the floor it reads against the truth) */
#define MS_BIAS     1.83f
#define HUM_FADE_MS 20.0
#define LF_BINS     4

typedef struct NrCh {
    float*  in;         /* N: the latest N samples */
    float*  acc;        /* N: overlap-add */
    float*  ready;      /* H: the next hop of output */
    float*  pclean;     /* nb: last frame's clean power estimate (decision-directed) */
    float*  gs;         /* nb: gain held in time */
    float*  profile;    /* nb: learned */
    double* lacc;       /* nb: learning */
    float*  psm, *cmin, *smin;   /* nb, nb, SUBWIN x nb: minimum statistics */
    float*  noise;      /* nb: the estimate in use */
    float*  pend;       /* nb: a profile handed over by gr_nr_profile_set */
    volatile uint32_t pseq;
    uint32_t pseen;
    bool    have_profile;
    double  hum[MAXH][2];
    float   plf[LF_BINS];   /* the lowest bins' power, averaged */
    float   red_db;
} NrCh;

struct GrNr {
    double     rate;
    int        ch, N, H, nb;
    GrNrParams p;
    GrFft      fft;
    float*     win, *frame, *re, *im, *pw, *g, *tmp;
    double*    pre;
    float*     shape;
    int        shape_of;            /* the preset the shape was made for, -1 none */
    int        cnt;
    int        V, vcount, upos;
    float      a_sm;
    float      alf[LF_BINS];
    /* learning */
    volatile int   learn_req;
    volatile float learn_seconds;
    int        learn_seen, learn_left, learn_total;
    volatile float learn_prog;
    /* hum */
    GrBiquad   hnow[MAXH], hprev[MAXH];
    int        nhum;
    float      hkey[4];             /* f0, harmonics, width, on */
    float      hum_t;
    int        hum_fade;
    NrCh       c[GR_DSP_MAX_CH];
};

void gr_nr_defaults(GrNrParams* p) {
    memset(p, 0, sizeof *p);
    p->mode = GR_NR_ADAPTIVE;
    p->preset = GR_NR_HISS;
    p->preset_level_db = -200.0f;
    p->reduction_db = 12.0f;
    p->sensitivity_db = 0.0f;
    p->smoothing = 0.5f;
    p->hum_hz = 50.0f;
    p->hum_harmonics = 12;
    p->hum_width_hz = 4.0f;
}

static float finite_or(float v, float d) { return v == v && v < 1e30f && v > -1e30f ? v : d; }

static GrNrParams nr_sane(GrNrParams p) {
    if (p.mode < GR_NR_LEARNED || p.mode > GR_NR_ADAPTIVE) p.mode = GR_NR_ADAPTIVE;
    if (p.preset < GR_NR_HISS || p.preset > GR_NR_HUM60) p.preset = GR_NR_HISS;
    p.preset_level_db = GR_CLAMP(finite_or(p.preset_level_db, -200.0f), -200.0f, 0.0f);
    p.reduction_db = GR_CLAMP(finite_or(p.reduction_db, 12.0f), 0.0f, 40.0f);
    p.sensitivity_db = GR_CLAMP(finite_or(p.sensitivity_db, 0.0f), -12.0f, 12.0f);
    p.smoothing = GR_CLAMP(finite_or(p.smoothing, 0.5f), 0.0f, 1.0f);
    p.hum_hz = GR_CLAMP(finite_or(p.hum_hz, 50.0f), 40.0f, 70.0f);
    p.hum_harmonics = GR_CLAMP(p.hum_harmonics, 1, MAXH);
    p.hum_width_hz = GR_CLAMP(finite_or(p.hum_width_hz, 4.0f), 0.5f, 20.0f);
    return p;
}

static void* zalloc(size_t n, size_t sz, bool* ok) {
    void* p = calloc(n, sz);
    if (!p) *ok = false;
    return p;
}

GrNr* gr_nr_create(double rate, int channels, int quality) {
    if (channels < 1 || channels > GR_DSP_MAX_CH || rate < GR_DSP_MIN_RATE || rate > GR_DSP_MAX_RATE) return NULL;
    GrNr* r = (GrNr*)calloc(1, sizeof *r);
    if (!r) return NULL;
    r->rate = rate; r->ch = channels;
    int N = 512;
    const int oct = (int)lrint(log2(rate / 48000.0));
    N = oct >= 0 ? N << oct : N >> -oct;
    if (quality) N *= 2;
    N = GR_CLAMP(N, 64, 4096);
    r->N = N; r->H = N / 4; r->nb = N / 2 + 1;
    bool ok = gr_fft_init(&r->fft, N);
    const size_t nb = (size_t)r->nb;
    r->win = (float*)zalloc((size_t)N, sizeof(float), &ok);
    r->frame = (float*)zalloc((size_t)N, sizeof(float), &ok);
    r->re = (float*)zalloc(nb, sizeof(float), &ok);
    r->im = (float*)zalloc(nb, sizeof(float), &ok);
    r->pw = (float*)zalloc(nb, sizeof(float), &ok);
    r->g = (float*)zalloc(nb, sizeof(float), &ok);
    r->tmp = (float*)zalloc(nb, sizeof(float), &ok);
    r->pre = (double*)zalloc(nb + 1, sizeof(double), &ok);
    r->shape = (float*)zalloc(nb, sizeof(float), &ok);
    for (int k = 0; k < channels; ++k) {
        NrCh* c = &r->c[k];
        c->in = (float*)zalloc((size_t)N, sizeof(float), &ok);
        c->acc = (float*)zalloc((size_t)N, sizeof(float), &ok);
        c->ready = (float*)zalloc((size_t)r->H, sizeof(float), &ok);
        c->pclean = (float*)zalloc(nb, sizeof(float), &ok);
        c->gs = (float*)zalloc(nb, sizeof(float), &ok);
        c->profile = (float*)zalloc(nb, sizeof(float), &ok);
        c->lacc = (double*)zalloc(nb, sizeof(double), &ok);
        c->psm = (float*)zalloc(nb, sizeof(float), &ok);
        c->cmin = (float*)zalloc(nb, sizeof(float), &ok);
        c->smin = (float*)zalloc(nb * SUBWIN, sizeof(float), &ok);
        c->noise = (float*)zalloc(nb, sizeof(float), &ok);
        c->pend = (float*)zalloc(nb, sizeof(float), &ok);
    }
    if (!ok) { gr_nr_free(r); return NULL; }
    for (int i = 0; i < N; ++i) r->win[i] = (float)sqrt(0.5 - 0.5 * cos(2.0 * GR_DSP_PI * i / N));
    r->V = GR_MAX(1, (int)lrint(MS_WINDOW_S * rate / (r->H * (double)SUBWIN)));
    r->a_sm = gr_dsp_coef_every(MS_SMOOTH_MS, rate, r->H);
    for (int b = 0; b < LF_BINS; ++b) {                 /* 1.5 periods of the bin's frequency (DC: of half a bin) */
        const double f = (b ? b : 0.5) * rate / N;
        r->alf[b] = gr_dsp_coef_every((float)(1500.0 / f), rate, r->H);
    }
    r->hum_fade = (int)(HUM_FADE_MS * 1e-3 * rate);
    r->shape_of = -1;
    gr_nr_defaults(&r->p);
    gr_nr_reset(r);
    return r;
}

void gr_nr_free(GrNr* r) {
    if (!r) return;
    gr_fft_free(&r->fft);
    free(r->win); free(r->frame); free(r->re); free(r->im); free(r->pw); free(r->g); free(r->tmp); free(r->pre); free(r->shape);
    for (int k = 0; k < r->ch; ++k) {
        NrCh* c = &r->c[k];
        free(c->in); free(c->acc); free(c->ready); free(c->pclean); free(c->gs); free(c->profile); free(c->lacc);
        free(c->psm); free(c->cmin); free(c->smin); free(c->noise); free(c->pend);
    }
    free(r);
}

void gr_nr_reset(GrNr* r) {
    const size_t nb = (size_t)r->nb;
    for (int k = 0; k < r->ch; ++k) {
        NrCh* c = &r->c[k];
        memset(c->in, 0, sizeof(float) * (size_t)r->N);
        memset(c->acc, 0, sizeof(float) * (size_t)r->N);
        memset(c->ready, 0, sizeof(float) * (size_t)r->H);
        memset(c->pclean, 0, sizeof(float) * nb);
        memset(c->noise, 0, sizeof(float) * nb);
        for (size_t b = 0; b < nb; ++b) { c->gs[b] = 1.0f; c->psm[b] = -1.0f; c->cmin[b] = FLT_MAX; }
        for (size_t b = 0; b < nb * SUBWIN; ++b) c->smin[b] = FLT_MAX;
        memset(c->hum, 0, sizeof c->hum);
        memset(c->plf, 0, sizeof c->plf);
        c->red_db = 0.0f;
    }
    r->cnt = 0; r->vcount = 0; r->upos = 0;
    r->learn_left = 0;
    r->nhum = 0;
    r->hkey[0] = r->hkey[1] = r->hkey[2] = r->hkey[3] = -1.0f;
    r->hum_t = 0.0f;
}

void gr_nr_set(GrNr* r, const GrNrParams* p) { r->p = *p; }

int gr_nr_latency(const GrNr* r) { return r->N; }
int gr_nr_bins(const GrNr* r) { return r->nb; }

void gr_nr_learn(GrNr* r, float seconds) {
    r->learn_seconds = GR_CLAMP(finite_or(seconds, 2.0f), 0.2f, 30.0f);
    r->learn_prog = 0.0f;
    r->learn_req = r->learn_req + 1;
}

float gr_nr_learn_progress(const GrNr* r) { return r->learn_prog; }

bool gr_nr_profile_get(const GrNr* r, int ch, float* power) {
    if (ch < 0 || ch >= r->ch || !r->c[ch].have_profile) return false;
    memcpy(power, r->c[ch].profile, sizeof(float) * (size_t)r->nb);
    return true;
}

void gr_nr_profile_set(GrNr* r, int ch, const float* power) {
    if (ch < 0 || ch >= r->ch) return;
    NrCh* c = &r->c[ch];
    volatile float* d = c->pend;
    c->pseq = c->pseq + 1;                              /* odd: being written */
    for (int b = 0; b < r->nb; ++b) d[b] = fmaxf(finite_or(power[b], 0.0f), 0.0f);
    c->pseq = c->pseq + 1;
}

void gr_nr_noise_db(const GrNr* r, int ch, const float* freqs, float* db, int n) {
    const float norm = 2.0f / (float)r->N;              /* sum of the window squared is N/2 */
    for (int i = 0; i < n; ++i) {
        int b = (int)lrint(freqs[i] / r->rate * r->N);
        b = GR_CLAMP(b, 0, r->nb - 1);
        const float v = ch >= 0 && ch < r->ch ? r->c[ch].noise[b] * norm : 0.0f;
        db[i] = v > 1e-20f ? 10.0f * log10f(v) : GR_DSP_FLOOR_DB;
    }
}

float gr_nr_reduction_db(const GrNr* r, int ch) { return ch >= 0 && ch < r->ch ? r->c[ch].red_db : 0.0f; }

/* ---- The preset shapes: relative power density against frequency, made mean 1 over the bins ---- */

static double shape_at(int preset, double f) {
    switch (preset) {
    case GR_NR_PINK: return 1.0 / fmax(f, 40.0);
    case GR_NR_HVAC: {                                  /* rumble under ~150 Hz, then the air's broadband hiss */
        const double rumble = 1.0 / (1.0 + pow(f / 150.0, 3.0));
        const double air = 0.02 / (1.0 + pow(f / 4000.0, 2.0));
        return rumble + air;
    }
    case GR_NR_FAN: {                                   /* a broad hump from ~150 Hz to ~2.5 kHz over a floor */
        const double a = (f / 150.0) * (f / 150.0);
        return a / (1.0 + a) / (1.0 + pow(f / 2500.0, 2.0)) + 0.01;
    }
    default: return 1.0;
    }
}

static void make_shape(GrNr* r, int preset) {
    double sum = 0.0;
    for (int b = 0; b < r->nb; ++b) {
        r->shape[b] = (float)shape_at(preset, b * r->rate / r->N);
        if (b > 0 && b < r->nb - 1) sum += r->shape[b];
    }
    const float k = (float)((r->nb - 2) / sum);
    for (int b = 0; b < r->nb; ++b) r->shape[b] *= k;
    r->shape_of = preset;
}

/* The k-th smallest of a[0..n) (reorders a) */
static float select_kth(float* a, int n, int k) {
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        const float piv = a[(lo + hi) / 2];
        int i = lo, j = hi;
        while (i <= j) {
            while (a[i] < piv) ++i;
            while (a[j] > piv) --j;
            if (i <= j) { const float t = a[i]; a[i] = a[j]; a[j] = t; ++i; --j; }
        }
        if (k <= j) hi = j; else if (k >= i) lo = i; else break;
    }
    return a[k];
}

/* ---- One frame of one channel ---- */

static void frame(GrNr* r, NrCh* c, const GrNrParams* p, bool learning, bool spectral) {
    const int N = r->N, nb = r->nb;
    for (int i = 0; i < N; ++i) r->frame[i] = c->in[i] * r->win[i];
    gr_fft_forward(&r->fft, r->frame, r->re, r->im);
    float* P = r->pw;
    for (int b = 0; b < nb; ++b) P[b] = r->re[b] * r->re[b] + r->im[b] * r->im[b];

    /* Minimum statistics, always running so switching modes finds it warm */
    const float a = r->a_sm;
    for (int b = 0; b < nb; ++b) {
        c->psm[b] = c->psm[b] < 0.0f ? P[b] : P[b] + (c->psm[b] - P[b]) * a;
        c->cmin[b] = fminf(c->cmin[b], c->psm[b]);
    }
    if (learning) for (int b = 0; b < nb; ++b) c->lacc[b] += P[b];

    /* A profile handed over from another thread */
    const uint32_t s1 = c->pseq;
    if (s1 != c->pseen && !(s1 & 1u)) {
        const volatile float* src = c->pend;
        for (int b = 0; b < nb; ++b) c->profile[b] = src[b];
        if (c->pseq == s1) { c->pseen = s1; c->have_profile = true; }
    }

    bool active = spectral;
    if (active) {
        if (p->mode == GR_NR_LEARNED) {
            if (c->have_profile) memcpy(c->noise, c->profile, sizeof(float) * (size_t)nb);
            else active = false;
        } else {
            for (int b = 0; b < nb; ++b) {
                float m = c->cmin[b];
                for (int u = 0; u < SUBWIN; ++u) m = fminf(m, c->smin[u * nb + b]);
                c->noise[b] = MS_BIAS * m;
            }
            if (p->mode == GR_NR_PRESET) {
                float level;
                if (p->preset_level_db > -150.0f) {
                    level = powf(10.0f, 0.1f * p->preset_level_db) * 0.5f * (float)N;
                } else {                                /* the shape fitted to the floor: the median ratio */
                    const int b0 = GR_MAX(1, (int)(150.0 * N / r->rate));
                    const int b1 = GR_MIN(nb - 2, (int)(GR_MIN(10000.0, 0.45 * r->rate) * N / r->rate));
                    int m = 0;
                    for (int b = b0; b <= b1; ++b) r->tmp[m++] = c->noise[b] / r->shape[b];
                    level = m ? select_kth(r->tmp, m, m / 2) : 0.0f;
                }
                /* The lowest bins gather whatever lies under ~50 Hz through the window, which no shape
                   predicts: there the tracked floor is taken when it is higher */
                for (int b = 0; b < nb; ++b) c->noise[b] = b < LF_BINS ? fmaxf(level * r->shape[b], c->noise[b]) : level * r->shape[b];
            }
        }
    }

    if (!active) {
        for (int b = 0; b < nb; ++b) { c->gs[b] = 1.0f; c->pclean[b] = P[b]; }
        c->red_db = 0.0f;
    } else {
        const float sens = powf(10.0f, 0.1f * p->sensitivity_db), gmin = powf(10.0f, -0.05f * p->reduction_db);
        const float add = 0.92f + 0.06f * p->smoothing;
        const float hold = gr_dsp_coef_every(5.0f + 75.0f * p->smoothing, r->rate, r->H);
        for (int b = 0; b < nb; ++b) {
            const float nk = c->noise[b] * sens + 1e-24f;
            /* The lowest bins see less than a period of their frequency per frame, so their power wanders
               for many hops together and would read as signal: there the SNR uses the power averaged over
               about 1.5 periods (only the first few bins; above, a hop is already longer) */
            float pb = P[b];
            if (b < LF_BINS) { c->plf[b] = pb + (c->plf[b] - pb) * r->alf[b]; pb = c->plf[b]; }
            const float gamma = pb / nk;
            const float xi = add * c->pclean[b] / nk + (1.0f - add) * fmaxf(gamma - 1.0f, 0.0f);
            const float g = fmaxf(xi / (1.0f + xi), gmin);
            c->gs[b] = g >= c->gs[b] ? g : g + (c->gs[b] - g) * hold;
            c->pclean[b] = c->gs[b] * c->gs[b] * pb;
        }
        /* Across frequency: a window of +-smoothing*(0.5 + 4% of the bin index) bins, by prefix sums */
        r->pre[0] = 0.0;
        for (int b = 0; b < nb; ++b) r->pre[b + 1] = r->pre[b] + c->gs[b];
        double ein = 0.0, eout = 0.0;
        for (int b = 0; b < nb; ++b) {
            const int w = (int)(p->smoothing * (0.5f + 0.04f * b));
            const int lo = GR_MAX(0, b - w), hi = GR_MIN(nb, b + w + 1);
            const float g = (float)((r->pre[hi] - r->pre[lo]) / (hi - lo));
            r->g[b] = g;
            ein += P[b]; eout += g * g * P[b];
        }
        c->red_db = ein > 0.0 && eout > 0.0 ? (float)(10.0 * log10(ein / eout)) : 0.0f;
        for (int b = 0; b < nb; ++b) { r->re[b] *= r->g[b]; r->im[b] *= r->g[b]; }
    }

    gr_fft_inverse(&r->fft, r->re, r->im, r->frame);
    for (int i = 0; i < N; ++i) c->acc[i] += r->frame[i] * r->win[i] * 0.5f;   /* sqrt-Hann twice overlaps to 2 */
    const int H = r->H;
    memcpy(c->ready, c->acc, sizeof(float) * (size_t)H);
    memmove(c->acc, c->acc + H, sizeof(float) * (size_t)(N - H));
    memset(c->acc + N - H, 0, sizeof(float) * (size_t)H);
    memmove(c->in, c->in + H, sizeof(float) * (size_t)(N - H));
}

static void hop(GrNr* r, const GrNrParams* p) {
    /* Learning starts and ends on a frame boundary, for every channel at once */
    if (r->learn_req != r->learn_seen) {
        r->learn_seen = r->learn_req;
        r->learn_total = r->learn_left = GR_MAX(1, (int)(r->learn_seconds * r->rate / r->H));
        for (int k = 0; k < r->ch; ++k) memset(r->c[k].lacc, 0, sizeof(double) * (size_t)r->nb);
    }
    const bool learning = r->learn_left > 0;
    const bool hum_preset = p->mode == GR_NR_PRESET && (p->preset == GR_NR_HUM50 || p->preset == GR_NR_HUM60);
    if (p->mode == GR_NR_PRESET && !hum_preset && r->shape_of != p->preset) make_shape(r, p->preset);
    for (int k = 0; k < r->ch; ++k) frame(r, &r->c[k], p, learning, !hum_preset);
    if (learning) {
        r->learn_left--;
        r->learn_prog = 1.0f - (float)r->learn_left / (float)r->learn_total;
        if (!r->learn_left) {
            for (int k = 0; k < r->ch; ++k) {
                NrCh* c = &r->c[k];
                for (int b = 0; b < r->nb; ++b) c->profile[b] = (float)(c->lacc[b] / r->learn_total);
                c->have_profile = true;
            }
            r->learn_prog = 1.0f;
        }
    }
    /* The minimum's sub-windows move on */
    if (++r->vcount >= r->V) {
        r->vcount = 0;
        for (int k = 0; k < r->ch; ++k) {
            NrCh* c = &r->c[k];
            memcpy(c->smin + (size_t)r->upos * (size_t)r->nb, c->cmin, sizeof(float) * (size_t)r->nb);
            memcpy(c->cmin, c->psm, sizeof(float) * (size_t)r->nb);
        }
        r->upos = (r->upos + 1) % SUBWIN;
    }
}

/* ---- The hum comb ---- */

static int hum_design(GrBiquad* s, double f0, int nh, double width, double rate) {
    int k = 0;
    for (int h = 1; h <= nh && k < MAXH && h * f0 < 0.45 * rate; ++h)
        s[k++] = gr_bq_design(GR_BQ_NOTCH, h * f0, h * f0 / width, 0.0, rate);
    return k;
}

static void hum_block(GrNr* r, const GrNrParams* p, const float* const* in, float* const* out, int n) {
    const bool hp = p->mode == GR_NR_PRESET && (p->preset == GR_NR_HUM50 || p->preset == GR_NR_HUM60);
    const bool on = p->hum_on || hp;
    const float f0 = hp ? (p->preset == GR_NR_HUM50 ? 50.0f : 60.0f) : p->hum_hz;
    const float key[3] = { f0, (float)p->hum_harmonics, p->hum_width_hz };
    bool ramp = false;
    if (on && (key[0] != r->hkey[0] || key[1] != r->hkey[1] || key[2] != r->hkey[2])) {
        const bool fresh = r->hkey[0] < 0.0f || r->hum_t <= 0.0f;
        const int was = r->nhum;
        r->nhum = hum_design(r->hnow, f0, p->hum_harmonics, p->hum_width_hz, r->rate);
        if (fresh) {
            for (int k = 0; k < r->nhum; ++k) r->hprev[k] = r->hnow[k];
        } else {
            /* sections that stay glide from where they were; new ones from nothing */
            static GrBiquad idle = { 1.0, 0.0, 0.0, 0.0, 0.0 };
            for (int k = was; k < r->nhum; ++k) r->hprev[k] = idle;
            ramp = true;
        }
        r->hkey[0] = key[0]; r->hkey[1] = key[1]; r->hkey[2] = key[2];
    }
    const float t0 = r->hum_t, step = 1.0f / (float)GR_MAX(1, r->hum_fade), dir = on ? step : -step;
    if (t0 <= 0.0f && !on) {
        for (int k = 0; k < r->ch; ++k) if (out[k] != in[k]) memcpy(out[k], in[k], sizeof(float) * (size_t)n);
        return;
    }
    for (int k = 0; k < r->ch; ++k) {
        const float* x = in[k];
        float* y = out[k];
        NrCh* c = &r->c[k];
        float t = t0;
        if (!ramp) {
            for (int i = 0; i < n; ++i) {
                const double v = x[i];
                double s = v;
                for (int h = 0; h < r->nhum; ++h) s = gr_bq_run(&r->hnow[h], c->hum[h], s);
                t = GR_CLAMP(t + dir, 0.0f, 1.0f);
                y[i] = (float)(v + (s - v) * t);
            }
        } else {
            const double inv = 1.0 / n;
            for (int i = 0; i < n; ++i) {
                const double v = x[i], f = (i + 1) * inv;
                double s = v;
                for (int h = 0; h < r->nhum; ++h) {
                    const GrBiquad* a = &r->hprev[h], *e = &r->hnow[h];
                    const GrBiquad b = { a->b0 + (e->b0 - a->b0) * f, a->b1 + (e->b1 - a->b1) * f, a->b2 + (e->b2 - a->b2) * f,
                                         a->a1 + (e->a1 - a->a1) * f, a->a2 + (e->a2 - a->a2) * f };
                    s = gr_bq_run(&b, c->hum[h], s);
                }
                t = GR_CLAMP(t + dir, 0.0f, 1.0f);
                y[i] = (float)(v + (s - v) * t);
            }
        }
    }
    if (ramp) for (int k = 0; k < r->nhum; ++k) r->hprev[k] = r->hnow[k];
    r->hum_t = GR_CLAMP(t0 + dir * n, 0.0f, 1.0f);
    if (r->hum_t <= 0.0f) for (int k = 0; k < r->ch; ++k) memset(r->c[k].hum, 0, sizeof r->c[k].hum);
}

void gr_nr_process(GrNr* r, const float* const* in, float* const* out, int n) {
    const unsigned csr = gr_dsp_flush_begin();
    const GrNrParams p = nr_sane(r->p);
    hum_block(r, &p, in, out, n);                       /* out holds the de-hummed input from here */
    const int H = r->H, N = r->N;
    int i = 0;
    while (i < n) {
        const int k = GR_MIN(H - r->cnt, n - i);
        for (int ch = 0; ch < r->ch; ++ch) {
            NrCh* c = &r->c[ch];
            float* y = out[ch] + i;
            memcpy(c->in + N - H + r->cnt, y, sizeof(float) * (size_t)k);
            memcpy(y, c->ready + r->cnt, sizeof(float) * (size_t)k);
        }
        r->cnt += k;
        i += k;
        if (r->cnt == H) { hop(r, &p); r->cnt = 0; }
    }
    gr_dsp_flush_end(csr);
}
