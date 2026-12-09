/* gr_latbench: the latency solver (engine/gr_latency) checked on a real production and timed on big graphs.

   1. A live production, worked by hand and by the solver: a camera and a screen composed into the picture,
      a presenter's microphone and a program's return (on a Greedy bus) mixed into the sound, talkback that
      must never wait, and the picture and the sound held together so lips match.
   2. Random graphs of 1 000 to 100 000 nodes: solve time.
   3. A loop is refused. */

#include "engine/gr_latency.h"
#include "base/gr_clock.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MS(x) ((GrTime)((x) * 1e6))
static double ms(GrTime t) { return (double)t / 1e6; }

static int failures;
static void expect(const char* what, GrTime got, GrTime want) {
    const bool ok = llabs(got - want) <= 1000;          /* to the microsecond */
    if (!ok) failures++;
    printf("  %-34s %9.3f ms  %s\n", what, ms(got), ok ? "ok" : "WRONG");
    if (!ok) printf("  %-34s %9.3f ms expected\n", "", ms(want));
}

static void production(void) {
    enum { CAMERA, SCREEN, COMPOSE, VIDEO_OUT, MIC, DAW, MIX, AUDIO_OUT, TALKBACK, N };
    GrLatNode n[N];
    memset(n, 0, sizeof n);
    const double frame = 1000.0 / 60.0;
    n[CAMERA].self = MS(3 * frame);                    /* a USB camera: three frames from sensor to delivery */
    n[SCREEN].self = MS(frame);                        /* desktop duplication: one frame */
    n[COMPOSE].self = MS(frame);                       /* the compositor renders a frame */
    n[VIDEO_OUT].self = MS(frame);  n[VIDEO_OUT].group = 1;   /* presented one frame later */
    n[MIC].self = MS(5.0);                             /* an ASIO input */
    n[DAW].self = MS(11.333);                          /* a program's return on a bus (its measured round trip) */
    n[MIX].self = MS(2.667);                           /* one 128-sample quantum */
    n[AUDIO_OUT].self = MS(5.667);  n[AUDIO_OUT].group = 1;   /* out through a bus */
    n[TALKBACK].self = MS(1.0);  n[TALKBACK].policy = GR_LAT_FAST;
    GrLatLink l[] = { { CAMERA, COMPOSE, 0, 0 }, { SCREEN, COMPOSE, 0, 0 }, { COMPOSE, VIDEO_OUT, 0, 0 },
                      { MIC, MIX, 0, 0 }, { DAW, MIX, 0, 0 }, { TALKBACK, MIX, 0, 0 }, { MIX, AUDIO_OUT, 0, 0 } };
    GrLatGraph g;
    memset(&g, 0, sizeof g);
    g.nodes = n; g.links = l; g.node_count = N; g.link_count = (uint32_t)(sizeof l / sizeof l[0]);
    const GrLatResult r = gr_lat_solve(&g);
    printf("A live production (worked by hand, then solved):\n");
    if (!r.ok) { printf("  not solved\n"); failures++; return; }
    expect("compositor lines up at", n[COMPOSE].in, MS(3 * frame));
    expect("  the screen waits", l[1].wait, MS(2 * frame));
    expect("picture out", n[VIDEO_OUT].out, MS(5 * frame));
    expect("mix lines up at", n[MIX].in, MS(11.333));
    expect("  the microphone waits", l[3].wait, MS(6.333));
    expect("  talkback waits", l[5].wait, 0);
    expect("sound held to meet the picture", n[AUDIO_OUT].group_wait, MS(5 * frame - 11.333 - 2.667 - 5.667));
    expect("sound delivered", n[AUDIO_OUT].deliver, MS(5 * frame));
    expect("picture delivered", n[VIDEO_OUT].deliver, MS(5 * frame));
    expect("induced in all", r.induced, MS(2 * frame) + MS(6.333) + MS(5 * frame - 11.333 - 2.667 - 5.667));
    gr_lat_free(&g);
}

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(uint32_t n) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng % n); }

static void timing(uint32_t N) {
    const uint32_t L = N * 3;
    GrLatNode* n = (GrLatNode*)calloc(N, sizeof *n);
    GrLatLink* l = (GrLatLink*)calloc(L, sizeof *l);
    for (uint32_t i = 0; i < N; ++i) {
        n[i].self = MS(rnd(2000) / 100.0);
        n[i].policy = rnd(20) == 0 ? GR_LAT_FAST : rnd(30) == 0 ? GR_LAT_DELAYED : GR_LAT_COORDINATED;
        n[i].hold = MS(rnd(100));
        n[i].group = i > N * 9 / 10 ? 1 + rnd(N / 1000 + 1) : 0;        /* the last tenth: outputs in sync groups */
    }
    uint32_t k = 0;
    for (uint32_t i = 1; i < N && k < L; ++i)                            /* links only to earlier nodes: no loop */
        for (int j = 0; j < 3 && k < L; ++j) { l[k].from = rnd(i); l[k].to = i; l[k].transport = MS(rnd(300) / 100.0); k++; }
    GrLatGraph g;
    memset(&g, 0, sizeof g);
    g.nodes = n; g.links = l; g.node_count = N; g.link_count = k;
    GrLatResult r = gr_lat_solve(&g);                                     /* the first sizes the scratch */
    const int reps = N >= 100000 ? 20 : 200;
    const int64_t t0 = gr_clock_ticks();
    for (int i = 0; i < reps; ++i) r = gr_lat_solve(&g);
    const double each = gr_clock_ticks_ms(gr_clock_ticks() - t0) / reps;
    printf("  %6u nodes, %6u links: %8.3f ms a solve (worst delivery %.1f ms, induced %.1f s in all)%s\n",
           N, k, each, ms(r.worst), (double)r.induced / 1e9, r.ok ? "" : "  NOT SOLVED");
    if (!r.ok) failures++;
    gr_lat_free(&g);
    free(n); free(l);
}

static void loop(void) {
    GrLatNode n[3];
    memset(n, 0, sizeof n);
    GrLatLink l[] = { { 0, 1, 0, 0 }, { 1, 2, 0, 0 }, { 2, 0, 0, 0 } };
    GrLatGraph g;
    memset(&g, 0, sizeof g);
    g.nodes = n; g.links = l; g.node_count = 3; g.link_count = 3;
    const bool refused = !gr_lat_solve(&g).ok;
    if (!refused) failures++;
    printf("A loop: %s\n", refused ? "refused, ok" : "ACCEPTED (wrong)");
    gr_lat_free(&g);
}

int main(void) {
    gr_clock_init();
    production();
    printf("Random graphs (three links a node, a tenth of them outputs in sync groups):\n");
    timing(1000);
    timing(10000);
    timing(100000);
    loop();
    printf(failures ? "%d FAILED\n" : "all ok\n", failures);
    return failures != 0;
}
