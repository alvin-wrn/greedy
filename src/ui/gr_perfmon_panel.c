#include "ui/gr_perfmon_panel.h"
#include "base/gr_budget.h"
#include "base/gr_events.h"
#include "ui/gr_controls.h"
#include <stdlib.h>
#include <string.h>

#define PERF_INTERVAL_MS 1000
#define READER_PERFMON   1           /* its own slot for the budgets' "recent" counts */

enum { HIT_SCROLL = 1 };

typedef struct View {
    GrPanel          panel;
    const GrGpuList* gpus;
    GrPerfmonExtraFn extra;
    void*            ctx;
    GrPerf*          perf;
    GrPerfView       v;
    GrScroll         scroll;
    GrBudgetStats*   budgets;
    int              budget_count, budget_cap;
    int              sub;
} View;

static View* view_of(GrPanel* p) { return (View*)p->ctx; }

static void on_sample(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (!v->perf || !gr_perf_read(v->perf, &v->v)) return;
    /* The deadlines are read with each sample, so "recent" means the last second */
    const int n = gr_budget_count();
    if (n > v->budget_cap) {
        GrBudgetStats* b = (GrBudgetStats*)realloc(v->budgets, (size_t)n * sizeof *b);
        if (b) { v->budgets = b; v->budget_cap = n; }
    }
    v->budget_count = GR_MIN(n, v->budget_cap);
    for (int i = 0; i < v->budget_count; ++i) gr_budget_read(i, &v->budgets[i], READER_PERFMON);
    gr_panel_damage_all(&v->panel);
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    View* v = view_of(p);
    GrPerfmonExtra e = v->extra(v->ctx);
    e.budgets = v->budgets;
    e.budget_count = v->budget_count;
    v->scroll.view = body.h;
    gr_scroll_clamp(&v->scroll);
    v->scroll.content = gr_perfmon_draw(ui, body, v->scroll.pos, &v->v, v->gpus, &e);
    gr_scroll_draw(ui, p, HIT_SCROLL, &v->scroll, body);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    (void)x; (void)y;
    View* v = view_of(p);
    if (gr_scroll_by(&v->scroll, dy)) gr_panel_damage_all(p);
    return true;
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    (void)x; (void)clicks; (void)shift; (void)ctrl;
    View* v = view_of(p);
    if (id == HIT_SCROLL) { gr_scroll_press(&v->scroll, &p->ui, p->body, y); gr_panel_damage_all(p); }
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    (void)x;
    View* v = view_of(p);
    if (id == HIT_SCROLL && gr_scroll_drag(&v->scroll, &p->ui, p->body, y)) gr_panel_damage_all(p);
}

static void hover(GrPanel* p, uint32_t before, uint32_t now) {
    (void)before; (void)now;
    gr_panel_damage(p, gr_scroll_track(&p->ui, p->body));
}

/* Measured only while it can be seen: hidden or closed, it costs nothing */
static void visible(GrPanel* p, bool on) {
    View* v = view_of(p);
    if (on && !v->perf) {
        v->perf = gr_perf_start(v->gpus, NULL, 0, PERF_INTERVAL_MS);
        v->sub = gr_event_subscribe(GR_EV_PERF, on_sample, v);
    } else if (!on && v->perf) {
        gr_event_unsubscribe(v->sub);
        gr_perf_stop(v->perf);
        v->perf = NULL;
        gr_perf_view_free(&v->v);
        memset(&v->v, 0, sizeof v->v);
        v->scroll.pos = 0.0f;
    }
}

GrPanel* gr_perfmon_panel_create(const GrGpuList* gpus, GrPerfmonExtraFn extra, void* ctx) {
    View* v = (View*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->gpus = gpus;
    v->extra = extra;
    v->ctx = ctx;
    GrPanel* p = &v->panel;
    p->id = "perfmon";
    p->title = L"Performance";
    p->ctx = v;
    p->draw = draw;
    p->wheel = wheel;
    p->press = press;
    p->drag = drag;
    p->hover = hover;
    p->visible = visible;
    return p;
}

void gr_perfmon_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    visible(p, false);
    gr_panel_free(p);
    free(v->budgets);
    free(v);
}
