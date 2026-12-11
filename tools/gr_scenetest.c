/* gr_scenetest: the production model (scene/gr_scene) checked step by step and timed at studio scale.
   Switching, tasks with parameters, spares, nesting, loops, saving and loading (byte for byte), latency
   compensation per scene, then big productions: flattening, running tasks, saving and loading. */

#include "scene/gr_scene.h"
#include "scene/gr_gradeedit.h"
#include "scene/gr_expr.h"
#include "scene/gr_arrange.h"
#include "scene/gr_paint.h"
#include "scene/gr_proc.h"
#include "scene/gr_names.h"
#include "scene/gr_animate.h"
#include "scene/gr_layout.h"
#include "scene/gr_taskedit.h"
#include "scene/gr_undo.h"
#include "media/gr_colorscope.h"
#include "base/gr_clock.h"
#include "base/gr_hdr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int failures, checks;
#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)
#define MS(x) ((GrTime)((x) * 1e6))

static GrSource* device(GrProduction* P, const wchar_t* name, int w, int h, double lat_ms, uint32_t ch) {
    GrSource* s = gr_src_add(P, GR_SRC_DEVICE, name);
    s->w = w; s->h = h; s->latency = MS(lat_ms); s->channels = ch; s->rate = ch ? 48000 : 0;
    s->res = 1;                                         /* as if the device were there */
    return s;
}

static void studio(void) {
    printf("A studio (switching, tasks, spares, nesting):\n");
    GrProduction P;
    gr_prod_init(&P);
    const GrObjId cam1 = device(&P, L"Cam 1", 1920, 1080, 50, 0)->id;
    const GrObjId cam2 = device(&P, L"Cam 2", 3840, 2160, 66.7, 0)->id;
    const GrObjId spare = device(&P, L"Cam 1 spare", 1920, 1080, 50, 0)->id;
    const GrObjId mic = device(&P, L"Presenter mic", 0, 0, 5, 1)->id;
    GrSource* score = gr_src_add(&P, GR_SRC_TITLE, L"Score");
    score->title = GR_TITLE_SCORE;
    gr_src_field(&P, score, "home", L"Home");
    gr_src_field(&P, score, "away", L"Away");
    const GrObjId score_id = score->id;
    GrSource* rep = gr_src_add(&P, GR_SRC_REPLAY, L"Replay A");
    rep->replay_of = cam1;
    gr_vec_push(&gr_src_get(&P, cam1)->spares, spare);

    GrScene* s1 = gr_scene_add(&P, L"Studio", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId s1id = s1->id;
    gr_layer_add(&P, s1, cam1);
    gr_layer_add(&P, s1, mic);
    GrLayer* sl = gr_layer_add(&P, s1, score_id);
    sl->visible = false;
    GrScene* s2 = gr_scene_add(&P, L"Wide", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId s2id = s2->id;
    gr_layer_add(&P, s2, cam2);
    CHECK(fabsf(s2->layers.items[0].w - 1920.0f) < 0.5f && fabsf(s2->layers.items[0].h - 1080.0f) < 0.5f, "a 4K camera fitted into an HD canvas");

    /* Switching */
    GrBank* b = gr_bank_add(&P, L"Main");
    gr_bank_program(&P, b, s1id);
    gr_bank_preview(&P, b, s2id);
    gr_bank_cut(&P, b);
    CHECK(b->program == s2id && b->preview == s1id, "a cut swaps program and preview");
    b->trans = GR_TRANS_MIX; b->trans_ms = 1000.0f;
    gr_bank_auto(&P, b, MS(0));
    gr_prod_tick(&P, MS(500));
    CHECK(b->running && fabsf(b->pos - 0.5f) < 0.01f, "a mix halfway at half its time");
    gr_prod_tick(&P, MS(1001));
    CHECK(!b->running && b->program == s1id && b->preview == s2id, "the mix ends on the scene it went to");
    gr_bank_tbar(&P, b, 0.3f);
    CHECK(b->running && b->manual && fabsf(b->pos - 0.3f) < 1e-6f, "the T-bar holds a transition where it is");
    gr_prod_tick(&P, MS(5000));
    CHECK(b->running && fabsf(b->pos - 0.3f) < 1e-6f, "time does not move a T-bar transition");
    gr_bank_tbar(&P, b, 1.0f);
    CHECK(!b->running && b->program == s2id, "the T-bar to the end takes it");
    /* Taking a scene to air in one go, and the transition's key points */
    CHECK(!gr_bank_go(&P, b, s2id, MS(6000)) && !gr_bank_go(&P, b, 9999, MS(6000)), "the scene on air, or none, can't go on air");
    CHECK(gr_bank_point_add(&P, b, 0.5f, 0.9f) == 1 && b->shape.n == 3, "a key point brings the transition's two ends");
    CHECK(gr_bank_go(&P, b, s1id, MS(6000)) && b->running, "a scene goes to air with the transition");
    gr_prod_tick(&P, MS(6500));
    CHECK(fabsf(gr_bank_shown(b) - 0.9f) < 0.02f && fabsf(b->pos - 0.5f) < 0.01f, "halfway in time it is where its key point says");
    CHECK(gr_bank_go(&P, b, s1id, MS(6600)) && !b->running && b->program == s1id, "asked again, it is there at once");
    gr_bank_point_move(&P, b, 0, 0.3f, 0.2f);
    CHECK(b->shape.x[0] == 0.0f && b->shape.y[0] == 0.2f, "a transition's first point stays at its start");
    gr_bank_point_remove(&P, b, 0);
    CHECK(b->shape.n == 3, "and isn't taken away while there are others");
    gr_bank_point_move(&P, b, 0, 0.0f, 0.0f);
    gr_bank_point_remove(&P, b, 1);
    CHECK(b->shape.n == 0 && gr_bank_shape_is(b) == GR_SHAPE_EVEN, "with none left it goes evenly again");
    {
        gr_bank_shape_set(&P, b, GR_SHAPE_HOLD);
        size_t tn;
        char* txt = gr_prod_text(&P, &tn);
        CHECK(txt && strstr(txt, "  shape = 0 0 0.35 0.5 0.65 0.5 1 1"), "the key points are in the production's file");
        free(txt);
        gr_bank_shape_set(&P, b, GR_SHAPE_EVEN);
    }
    b->trans = GR_TRANS_CUT;
    CHECK(gr_bank_go(&P, b, s2id, MS(7000)) && b->program == s2id && !b->running, "with a cut it is on air at once");
    b->trans = GR_TRANS_MIX;

    /* A task with parameters: show the score with the teams it is called with, take it away after 3 s */
    GrTask* t = gr_task_add(&P, L"Goal");
    gr_task_param(t, L"team", L"Home");
    gr_task_param(t, L"minute", L"0");
    gr_task_step(t, GR_ACT_PREVIEW, L"Studio", "", L"");
    gr_task_step(t, GR_ACT_CUT, L"", "", L"");
    gr_task_step(t, GR_ACT_FIELD, L"Score", "home", L"$team");
    gr_task_step(t, GR_ACT_FIELD, L"Score", "minute", L"$minute'");
    gr_task_step(t, GR_ACT_SHOW, L"Studio/Score", "", L"");
    gr_task_step(t, GR_ACT_WAIT, L"", "", L"3000");
    gr_task_step(t, GR_ACT_HIDE, L"Studio/Score", "", L"");
    const GrObjId goal = t->id;
    const wchar_t* args[] = { L"Lions", L"77" };
    CHECK(gr_task_run(&P, goal, args, 2, MS(10000)), "the task runs");
    GrScene* st = gr_scene_get(&P, s1id);
    CHECK(b->program == s1id, "the task cut to the studio");
    CHECK(!wcscmp(gr_src_field_get(gr_src_get(&P, score_id), "home"), L"Lions"), "the parameter filled the title");
    {
        GrTask* g2 = gr_task_add(&P, L"Point");
        gr_task_step(g2, GR_ACT_FIELD, L"Score", "points", L"+=2");
        const GrObjId g2id = g2->id;
        gr_task_run(&P, g2id, NULL, 0, 0);
        gr_task_run(&P, g2id, NULL, 0, 0);
        CHECK(!wcscmp(gr_src_field_get(gr_src_get(&P, score_id), "points"), L"4"), "a field counts up with +=");
        gr_task_remove(&P, g2id);
    }
    CHECK(!wcscmp(gr_src_field_get(gr_src_get(&P, score_id), "minute"), L"77'"), "a parameter inside a text");
    CHECK(st->layers.items[2].visible, "the score is shown");
    gr_prod_tick(&P, MS(12999));
    CHECK(st->layers.items[2].visible && P.runs.count == 1, "still shown before its wait ends");
    gr_prod_tick(&P, MS(13000));
    CHECK(!st->layers.items[2].visible && P.runs.count == 0, "taken away when the wait ends, and the run is over");
    const wchar_t* one[] = { L"Bears" };
    gr_task_run(&P, goal, one, 1, MS(20000));
    gr_prod_tick(&P, MS(23000));                        /* its wait over: the score away again */
    CHECK(!st->layers.items[2].visible, "the second run took the score away too");
    CHECK(!wcscmp(gr_src_field_get(gr_src_get(&P, score_id), "minute"), L"0'"), "a missing argument takes its default");

    /* Any property by name, relative values */
    GrTask* nudge = gr_task_add(&P, L"Nudge");
    gr_task_step(nudge, GR_ACT_SET, L"Studio/Cam 1", "x", L"+=10");
    gr_task_step(nudge, GR_ACT_SET, L"Studio/Cam 1", "opacity", L"-=0.25");
    gr_task_step(nudge, GR_ACT_SET, L"Main", "trans", L"wipe");
    gr_task_step(nudge, GR_ACT_SET, L"Main", "preview", L"Wide");
    const float x0 = st->layers.items[0].x;
    gr_task_run(&P, nudge->id, NULL, 0, MS(30000));
    CHECK(fabsf(st->layers.items[0].x - (x0 + 10.0f)) < 1e-4f, "+= moves a number");
    CHECK(fabsf(st->layers.items[0].opacity - 0.75f) < 1e-6f, "-= moves a number");
    CHECK(b->trans == GR_TRANS_WIPE && b->preview == s2id, "an enumeration and a scene set by name");
    gr_task_step(nudge, GR_ACT_SET, L"Studio/Cam 1", "opacity", L"-=5");
    gr_task_run(&P, nudge->id, NULL, 0, MS(30001));
    CHECK(st->layers.items[0].opacity == 0.0f, "a property stays in its range");
    GrTask* bad = gr_task_add(&P, L"Bad");
    gr_task_step(bad, GR_ACT_SHOW, L"Nowhere/Nothing", "", L"");
    CHECK(!gr_task_run(&P, bad->id, NULL, 0, MS(1)) && P.error[0], "a task naming nothing says so");

    /* Spares */
    GrTask* sp = gr_task_add(&P, L"Take spare");
    gr_task_step(sp, GR_ACT_SPARE, L"Cam 1", "", L"");
    gr_task_run(&P, sp->id, NULL, 0, MS(40000));
    CHECK(gr_src_get(&P, cam1)->using_spare == spare && gr_src_live(&P, cam1)->id == spare, "the next spare taken by a task");
    gr_task_run(&P, sp->id, NULL, 0, MS(40001));
    CHECK(gr_src_get(&P, cam1)->using_spare == 0, "past the last spare: the camera itself again");
    st->layers.items[0].opacity = 1.0f;                 /* the nudges above left it at 0 */
    gr_src_get(&P, cam1)->auto_spare = true;
    gr_src_get(&P, cam1)->res = 0;                      /* unplugged */
    gr_src_get(&P, cam1)->kind = GR_SRC_COLOR;          /* (resolve would look it up; only spares are tested here) */
    gr_src_get(&P, cam1)->kind = GR_SRC_DEVICE;
    {
        /* what gr_prod_resolve does after the registry lost it */
        GrSource* c = gr_src_get(&P, cam1);
        if (!c->res && c->auto_spare && !c->using_spare) c->using_spare = c->spares.items[0];
    }
    GrDrawList items = { 0 };
    gr_scene_flatten(&P, s1id, &items);
    CHECK(items.count >= 1 && items.items[0].source == spare, "a lost camera is drawn from its spare");

    /* Replays */
    GrTask* mk = gr_task_add(&P, L"Mark");
    gr_task_step(mk, GR_ACT_MARK, L"Replay A", "", L"");
    gr_task_run(&P, mk->id, NULL, 0, MS(50000));
    gr_task_run(&P, mk->id, NULL, 0, MS(52000));
    GrTask* pl = gr_task_add(&P, L"Play");
    gr_task_step(pl, GR_ACT_REPLAY, L"Replay A", "", L"");
    gr_task_step(pl, GR_ACT_SET, L"Replay A", "replay_speed", L"0.25");
    gr_task_run(&P, pl->id, NULL, 0, MS(53000));
    GrSource* r = gr_src_find(&P, L"Replay A");
    CHECK(r->marks.count == 2 && r->marks.items[1] == MS(52000) && r->play_mark == 1 && fabsf(r->replay_speed - 0.25f) < 1e-6f, "marks, then the last one played slowly");

    /* Nesting */
    GrSource* nest = gr_src_add(&P, GR_SRC_SCENE, L"Studio box");
    nest->scene = s1id;
    const GrObjId nest_id = nest->id;
    GrScene* pip = gr_scene_add(&P, L"PiP", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId pip_id = pip->id;
    gr_layer_add(&P, pip, cam2);
    GrLayer* box = gr_layer_add(&P, pip, nest_id);
    box->x = 960; box->y = 540; box->w = 960; box->h = 540;
    gr_scene_flatten(&P, pip_id, &items);
    CHECK(items.count == 2 && items.items[1].depth == 1, "a nested scene's layers come out of it");
    if (items.count == 2) {
        const GrLayer* c1 = &gr_scene_get(&P, s1id)->layers.items[0];
        CHECK(fabsf(items.items[1].x - (960.0f + c1->x * 0.5f)) < 0.01f && fabsf(items.items[1].w - c1->w * 0.5f) < 0.01f, "placed and scaled into the box");
        CHECK(fabsf(items.items[1].opacity - c1->opacity) < 1e-6f && items.items[1].clip_w == 960.0f, "its opacity, clipped to the box");
    }
    GrSource* pipsrc = gr_src_add(&P, GR_SRC_SCENE, L"PiP box");
    pipsrc->scene = pip_id;
    CHECK(!gr_layer_add(&P, gr_scene_get(&P, s1id), pipsrc->id), "a scene cannot go inside a scene that shows it");

    /* Latency of the studio: the presenter's sound waits for the slowest camera so lips match */
    GrTimeList waits = { 0 };
    gr_src_get(&P, cam1)->using_spare = 0;
    gr_src_get(&P, cam1)->res = 1;
    const GrSceneLatency lat = gr_scene_latency(&P, s1id, MS(20), &waits);
    CHECK(lat.ok && lat.worst == MS(70), "the scene leaves when its slowest camera has been composed");
    CHECK(waits.count == 3, "a wait per layer");
    printf("  studio latency %.1f ms, induced %.1f ms in all\n", (double)lat.worst / 1e6, (double)lat.induced / 1e6);

    /* A source's sound processing, set by name as tasks and the panels do */
    GrSource* snd = gr_src_get(&P, mic);
    const GrObjId mic_id = mic;
    CHECK(gr_prop_set(&P, GR_OBJ_SOURCE, snd, gr_prop_find(GR_OBJ_SOURCE, "fx.comp.on"), L"true") &&
          gr_prop_set(&P, GR_OBJ_SOURCE, snd, gr_prop_find(GR_OBJ_SOURCE, "fx.eq3.gain"), L"-4.5") &&
          gr_prop_set(&P, GR_OBJ_SOURCE, snd, gr_prop_find(GR_OBJ_SOURCE, "fx.nr.preset"), L"hvac") &&
          gr_prop_set(&P, GR_OBJ_SOURCE, snd, gr_prop_find(GR_OBJ_SOURCE, "fx.gate.threshold"), L"-=5"),
          "sound settings set by name, relative ones too");
    CHECK(snd->fx.comp_on && snd->fx.eq[2].gain_db == -4.5f && snd->fx.nr_preset == GR_NR_HVAC && snd->fx.gate_threshold_db == -55.0f, "landing in the strip's settings");
    CHECK(snd->mix_afv && snd->mix_fader == 0.0f && gr_prop_set(&P, GR_OBJ_SOURCE, snd, gr_prop_find(GR_OBJ_SOURCE, "mix.fader"), L"-6.5") &&
          gr_prop_set(&P, GR_OBJ_SOURCE, snd, gr_prop_find(GR_OBJ_SOURCE, "mix.afv"), L"false") && snd->mix_fader == -6.5f && !snd->mix_afv,
          "its place in the mix: following the programme at first, set by name");

    /* Saving and loading, byte for byte */
    wchar_t a[MAX_PATH], bb[MAX_PATH];
    GetTempPathW(MAX_PATH, a);
    wcscpy(bb, a);
    wcscat(a, L"gr_scenetest_a.greedy");
    wcscat(bb, L"gr_scenetest_b.greedy");
    CHECK(gr_prod_save(&P, a), "saved");
    GrProduction Q;
    gr_prod_init(&Q);
    CHECK(gr_prod_load(&Q, a), "loaded");
    CHECK(gr_prod_save(&Q, bb), "saved again");
    FILE* fa = _wfopen(a, L"rb");
    FILE* fb = _wfopen(bb, L"rb");
    bool same = fa && fb;
    while (same) { const int x = fgetc(fa), y = fgetc(fb); if (x != y) same = false; if (x == EOF || y == EOF) break; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same, "what was loaded saves to the same bytes");
    {
        const GrSource* qm = gr_src_get(&Q, mic_id);
        CHECK(qm && qm->fx.comp_on && qm->fx.eq[2].gain_db == -4.5f && qm->fx.nr_preset == GR_NR_HVAC && qm->fx.gate_threshold_db == -55.0f &&
              !qm->fx.lim_on && qm->fx.lim_ceiling_dbtp == -1.0f, "sound settings come back; the rest stays at a new source's");
        CHECK(qm && qm->mix_fader == -6.5f && !qm->mix_afv && qm->mix_pan == 0.0f && !qm->mix_mute, "and its place in the mix");
        FILE* fs = _wfopen(a, L"rb");
        int fx_lines = 0, mix_lines = 0;
        char line[512];
        while (fs && fgets(line, sizeof line, fs)) { if (strstr(line, " fx.")) fx_lines++; if (strstr(line, " mix.")) mix_lines++; }
        if (fs) fclose(fs);
        CHECK(fx_lines == 4 && mix_lines == 2, "only the sound settings changed are written");
    }
    CHECK(Q.tasks.count == P.tasks.count && Q.scenes.count == P.scenes.count && Q.next_id == P.next_id, "everything came back");
    const GrTask* qg = gr_task_find(&Q, L"Goal");
    CHECK(qg && qg->steps.count == 6 && qg->params.count == 2 && !wcscmp(qg->steps.items[3].value, L"$minute'") && qg->steps.items[5].at_ms == 3000.0f,
          "tasks come back with their steps and parameters (the wait as the next step's moment)");
    DeleteFileW(a);
    DeleteFileW(bb);
    gr_prod_free(&Q);
    gr_drawlist_free(&items);
    gr_vec_free(&waits);
    gr_prod_free(&P);
}

static void scale(void) {
    printf("At studio scale:\n");
    GrProduction P;
    gr_prod_init(&P);
    const int NSRC = 2000, NSCENE = 500, NLAYER = 64;
    for (int i = 0; i < NSRC; ++i) {
        wchar_t n[32];
        swprintf(n, 32, L"Source %d", i);
        device(&P, n, 1920, 1080, 20 + i % 60, i % 3 == 0 ? 2 : 0);
    }
    for (int k = 0; k < NSCENE; ++k) {
        wchar_t n[32];
        swprintf(n, 32, L"Scene %d", k);
        GrScene* sc = gr_scene_add(&P, n, 1920, 1080, (GrRate){ 60, 1 });
        for (int j = 0; j < NLAYER; ++j) gr_layer_add(&P, sc, P.sources.items[(k * 7 + j * 13) % NSRC].id);
    }
    /* A big scene: a multiview of 1 000 layers, with 3 levels of nesting on top */
    GrScene* big = gr_scene_add(&P, L"Multiview", 3840, 2160, (GrRate){ 60, 1 });
    const GrObjId big_id = big->id;
    for (int j = 0; j < 1000; ++j) { GrLayer* l = gr_layer_add(&P, gr_scene_get(&P, big_id), P.sources.items[j % NSRC].id); l->x = (float)(j % 40) * 96; l->y = (float)(j / 40) * 86; l->w = 96; l->h = 86; }
    GrObjId inner = big_id;
    for (int d = 0; d < 3; ++d) {
        GrSource* s = gr_src_add(&P, GR_SRC_SCENE, L"nest");
        s->scene = inner;
        GrScene* sc = gr_scene_add(&P, L"level", 3840, 2160, (GrRate){ 60, 1 });
        gr_layer_add(&P, sc, s->id);
        inner = sc->id;
    }
    GrDrawList items = { 0 };
    int64_t t0 = gr_clock_ticks();
    const int reps = 2000;
    for (int i = 0; i < reps; ++i) gr_scene_flatten(&P, inner, &items);
    printf("  flatten: 1 000 layers 3 scenes deep %.2f us (%zu items)\n", gr_clock_ticks_ms(gr_clock_ticks() - t0) * 1000.0 / reps, items.count);
    CHECK(items.count == 1000 && items.items[999].depth == 3, "every layer of the nested multiview drawn");
    t0 = gr_clock_ticks();
    for (int i = 0; i < reps; ++i) gr_scene_flatten(&P, P.scenes.items[i % NSCENE].id, &items);
    printf("  flatten: a 64-layer scene %.2f us\n", gr_clock_ticks_ms(gr_clock_ticks() - t0) * 1000.0 / reps);

    GrTimeList waits = { 0 };
    t0 = gr_clock_ticks();
    GrSceneLatency lat = { 0 };
    for (int i = 0; i < 200; ++i) lat = gr_scene_latency(&P, big_id, MS(16.7), &waits);
    printf("  latency: the 1 000-layer scene %.3f ms (worst %.1f ms)\n", gr_clock_ticks_ms(gr_clock_ticks() - t0) / 200, (double)lat.worst / 1e6);
    CHECK(lat.ok, "solved");

    /* Tasks: 1 000 live runs at once, each a set and a wait, ticked like a 60 Hz loop */
    GrTask* t = gr_task_add(&P, L"Pulse");
    gr_task_param(&*t, L"layer", L"");
    gr_task_step(t, GR_ACT_SET, L"$layer", "opacity", L"-=0.1");
    gr_task_step(t, GR_ACT_WAIT, L"", "", L"100");
    gr_task_step(t, GR_ACT_SET, L"$layer", "opacity", L"+=0.1");
    const GrObjId tid = t->id;
    t0 = gr_clock_ticks();
    for (int i = 0; i < 1000; ++i) {
        wchar_t path[64];
        swprintf(path, 64, L"Scene %d/Source %d", i % NSCENE, ((i % NSCENE) * 7) % NSRC);
        const wchar_t* a[] = { path };
        gr_task_run(&P, tid, a, 1, MS(0));
    }
    const double start_ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);
    t0 = gr_clock_ticks();
    int ticks = 0;
    for (GrTime now = 0; P.runs.count && ticks < 100; now += MS(16.7), ++ticks) gr_prod_tick(&P, now);
    printf("  tasks: 1 000 started %.2f ms, ticked to the end in %d ticks, %.3f ms a tick\n", start_ms, ticks, gr_clock_ticks_ms(gr_clock_ticks() - t0) / ticks);
    CHECK(P.runs.count == 0, "every run ended");

    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"gr_scenetest_big.greedy");
    t0 = gr_clock_ticks();
    CHECK(gr_prod_save(&P, path), "the big production saved");
    const double save_ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);
    GrProduction Q;
    gr_prod_init(&Q);
    t0 = gr_clock_ticks();
    CHECK(gr_prod_load(&Q, path), "and loaded");
    const double load_ms = gr_clock_ticks_ms(gr_clock_ticks() - t0);
    size_t layers = 0;
    for (size_t i = 0; i < Q.scenes.count; ++i) layers += Q.scenes.items[i].layers.count;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    GetFileAttributesExW(path, GetFileExInfoStandard, &fa);
    printf("  file: %zu sources, %zu scenes, %zu layers, %.1f MB: saved %.0f ms, loaded %.0f ms\n", Q.sources.count, Q.scenes.count, layers, fa.nFileSizeLow / 1048576.0, save_ms, load_ms);
    CHECK(layers == (size_t)NSCENE * NLAYER + 1000 + 3, "every layer came back");
    DeleteFileW(path);
    gr_prod_free(&Q);
    gr_drawlist_free(&items);
    gr_vec_free(&waits);
    gr_prod_free(&P);
}

/* Grading: curves through their points without overshoot, hue curves around the wheel, the tables */
static void grading(void) {
    printf("Grading (curves, hue curves, levels, tables):\n");
    GrGrade g;
    gr_grade_default(&g);
    static float lut[GR_LUT_ROWS * GR_LUT_N];
    gr_grade_luts(&g, lut);
    float worst = 0.0f;
    for (int c = 0; c < 3; ++c) for (int i = 0; i < GR_LUT_N; ++i) worst = fmaxf(worst, fabsf(lut[c * GR_LUT_N + i] - (float)i / (GR_LUT_N - 1)));
    for (int c = 3; c < 6; ++c) for (int i = 0; i < GR_LUT_N; ++i) worst = fmaxf(worst, fabsf(lut[c * GR_LUT_N + i] - 0.5f));
    CHECK(worst < 1e-5f && gr_grade_neutral(&g) && !gr_grade_hue_active(&g), "a new grade changes nothing");
    GrCurve* m = &g.curve[GR_CURVE_MASTER];
    const int i = gr_curve_add(m, false, 0.25f, 0.4f);
    CHECK(m->n == 3 && i == 1 && m->x[0] == 0.0f && m->x[2] == 1.0f, "a first point brings the two ends");
    CHECK(fabsf(gr_curve_eval(m, false, 0.25f) - 0.4f) < 1e-5f, "the curve goes through its point");
    float lo = 1.0f, prev = -1.0f;
    bool mono = true;
    for (int k = 0; k <= 1000; ++k) { const float y = gr_curve_eval(m, false, k / 1000.0f); mono &= y >= prev - 1e-6f; prev = y; lo = fminf(lo, y); }
    CHECK(mono && lo >= 0.0f, "rising points make a rising curve: no overshoot");
    CHECK(gr_curve_move(m, false, 1, 0.99f, 0.5f) == 1 && m->x[1] < m->x[2], "a point never passes its neighbour");
    gr_curve_remove(m, false, 1);
    gr_curve_remove(m, false, 0);
    CHECK(m->n == 0, "taking the ends away straightens it");
    /* Hue: pure red sits at 0, the colour of a hue comes back with it */
    float ch, y;
    { const float hr = gr_hue_of(1, 0, 0, &ch, &y); CHECK(fminf(hr, 1.0f - hr) < 1e-4f, "red is where the hue axis starts"); }
    float rgb[3];
    const float h = gr_hue_of(0.2f, 0.6f, 0.9f, &ch, &y);
    gr_hue_color(h, ch, y, rgb);
    CHECK(fabsf(rgb[0] - 0.2f) + fabsf(rgb[1] - 0.6f) + fabsf(rgb[2] - 0.9f) < 1e-4f, "hue, chroma and luma give the colour back");
    GrCurve* hs = &g.curve[GR_CURVE_HUE_SAT];
    gr_curve_add(hs, true, 0.98f, 0.9f);
    CHECK(hs->n == 1, "a hue curve has only the points put on it");
    CHECK(fabsf(gr_curve_eval(hs, true, 0.98f) - 0.9f) < 1e-4f && gr_curve_eval(hs, true, 0.03f) > 0.6f, "a hue point changes the colours around it, across the ends");
    CHECK(fabsf(gr_curve_eval(hs, true, 0.48f) - 0.5f) < 1e-5f && fabsf(gr_curve_eval(hs, true, 0.2f) - 0.5f) < 1e-5f, "and leaves the rest alone");
    {
        GrCurve two = { 0 };
        gr_curve_add(&two, true, 0.1f, 0.8f);
        float jump = 0.0f, was = -1.0f;
        for (int q = 0; q < 900; ++q) {
            GrCurve t2 = two;
            gr_curve_add(&t2, true, 0.15f + q * 0.0009f, 0.8f);
            const float yv = gr_curve_eval(&t2, true, 0.1f + (0.05f + q * 0.0009f) * 0.5f);
            if (was >= 0.0f) jump = fmaxf(jump, fabsf(yv - was));
            was = yv;
        }
        CHECK(jump < 0.02f, "two hue points drawn apart let go of each other smoothly");
        float seam = 0.0f;
        for (int q = 0; q <= 100; ++q) { GrCurve t3 = { 0 }; gr_curve_add(&t3, true, q / 100.0f, 0.9f); seam = fmaxf(seam, fabsf(gr_curve_eval(&t3, true, 0.9999f) - gr_curve_eval(&t3, true, 0.0f))); }
        CHECK(seam < 0.01f, "a hue point anywhere leaves no seam at red");
    }
    const float a = gr_curve_eval(hs, true, 0.999f), b = gr_curve_eval(hs, true, 0.001f);
    CHECK(fabsf(a - b) < 0.02f, "a hue curve joins itself across the ends");
    CHECK(gr_grade_hue_active(&g), "a raised hue curve turns the hue part on");
    /* Levels: the input white at 0.5 makes 0.5 full */
    GrGrade l;
    gr_grade_default(&l);
    l.lv.in_white = 0.5f;
    gr_grade_luts(&l, lut);
    CHECK(fabsf(lut[GR_LUT_N / 2] - 1.0f) < 0.01f && fabsf(lut[GR_LUT_N / 4] - 0.5f) < 0.01f, "levels stretch the input range");
    /* Timing: a grade with every curve in use */
    for (int c = 0; c < GR_CURVES; ++c) for (int k = 0; k < 8; ++k) gr_curve_add(&g.curve[c], gr_curve_periodic(c), (k + 0.5f) / 8.0f, 0.3f + 0.05f * k);
    const uint64_t t0 = gr_clock_ticks();
    for (int r = 0; r < 100; ++r) gr_grade_luts(&g, lut);
    printf("  the six tables of a grade with every curve in use: %.1f us\n", gr_clock_ticks_ms(gr_clock_ticks() - t0) * 10.0);
    /* Kept in the production's file */
    GrProduction P;
    gr_prod_init(&P);
    GrSource* s = gr_src_add(&P, GR_SRC_DEVICE, L"Cam");
    s->grade = g.lv;
    s->grade.gamma = 1.3f;
    memcpy(gr_src_curves(s), g.curve, sizeof g.curve);
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"gr_scenetest_grade.greedy");
    gr_prod_save(&P, path);
    GrProduction Q;
    gr_prod_init(&Q);
    gr_prod_load(&Q, path);
    DeleteFileW(path);
    GrGrade ga, gb;
    gr_src_grade(&P.sources.items[0], &ga);
    if (Q.sources.count) gr_src_grade(&Q.sources.items[0], &gb);
    CHECK(Q.sources.count == 1 && !memcmp(&ga, &gb, sizeof ga), "a grade comes back from the file exactly");
    gr_prod_free(&Q);
    gr_prod_free(&P);
}

/* Editing a grade apart from any interface: which source keeps it, and every change in bounds */
static void grade_editing(void) {
    GrProduction P;
    gr_prod_init(&P);
    CHECK(gr_grade_source(&P, 0, L"C:\\clips\\a.mov", false) == 0, "no source is made just to look");
    const GrObjId s = gr_grade_source(&P, 0, L"C:\\clips\\a.mov", true);
    CHECK(s && gr_grade_source(&P, 0, L"c:\\CLIPS\\A.MOV", true) == s && P.sources.count == 1, "a file keeps one source, whatever its case");
    GrGrade g;
    gr_grade_of(&P, s, &g);
    CHECK(gr_grade_neutral(&g), "a new source's grade changes nothing");
    gr_grade_set_level(&P, s, GR_LEVEL_IN_WHITE, 0.3f);
    gr_grade_set_level(&P, s, GR_LEVEL_IN_BLACK, 0.9f);
    gr_grade_of(&P, s, &g);
    CHECK(g.lv.in_black < g.lv.in_white && fabsf(g.lv.in_white - 0.3f) < 1e-6f, "an input black never passes its white");
    gr_grade_set_level(&P, s, GR_LEVEL_GAMMA, 50.0f);
    gr_grade_set_level(&P, s, GR_LEVEL_SATURATION, -1.0f);
    gr_grade_of(&P, s, &g);
    CHECK(g.lv.gamma <= 10.0f && g.lv.saturation == 0.0f, "gamma and saturation kept in bounds");
    CHECK(fabsf(gr_level_gamma_pos(gr_level_gamma_at(0.3f)) - 0.3f) < 1e-4f && fabsf(gr_level_gamma_at(0.5f) - 1.0f) < 1e-5f,
          "the gamma handle's place and its gamma agree");
    gr_grade_set_bypass(&P, s, true);
    gr_grade_reset_levels(&P, s);
    gr_grade_of(&P, s, &g);
    CHECK(!g.lv.on && g.lv.in_white == 1.0f && g.lv.gamma == 1.0f, "a reset keeps the bypass as it was");
    const int i = gr_grade_point_add(&P, s, GR_CURVE_MASTER, 0.5f, 0.7f);
    gr_grade_of(&P, s, &g);
    CHECK(i >= 0 && g.curve[GR_CURVE_MASTER].n == 3 && fabsf(gr_curve_eval(&g.curve[GR_CURVE_MASTER], false, 0.5f) - 0.7f) < 1e-4f,
          "a point added lies on the curve, its ends seeded");
    const int j = gr_grade_point_move(&P, s, GR_CURVE_MASTER, i, 0.25f, 0.4f);
    gr_grade_point_remove(&P, s, GR_CURVE_MASTER, j);
    gr_grade_of(&P, s, &g);
    CHECK(j >= 0 && g.curve[GR_CURVE_MASTER].n == 2, "a point moved and taken away");
    /* White balance: a warm grey picked comes out neutral through the tables, its luminance kept */
    const float warm[3] = { 0.62f, 0.50f, 0.38f };
    CHECK(gr_grade_balance_pick(&P, s, warm), "a warm grey stands for neutral");
    const float red[3] = { 0.9f, 0.05f, 0.02f };
    CHECK(!gr_grade_balance_pick(&P, s, red), "a saturated red can't stand for neutral");
    gr_grade_reset_curve(&P, s, GR_CURVE_MASTER);
    gr_grade_set_bypass(&P, s, false);
    gr_grade_of(&P, s, &g);
    {
        static float lut[GR_LUT_ROWS * GR_LUT_N];
        gr_grade_luts(&g, lut);
        float o[3], yin = 0.0f, yout = 0.0f;
        const float k709[3] = { 0.2126f, 0.7152f, 0.0722f };
        for (int c = 0; c < 3; ++c) {
            const float fi = warm[c] * (GR_LUT_N - 1);
            const int i0 = (int)fi;
            o[c] = lut[c * GR_LUT_N + i0] + (lut[c * GR_LUT_N + i0 + 1] - lut[c * GR_LUT_N + i0]) * (fi - i0);
            yin += k709[c] * gr_srgb_decode(warm[c]);
            yout += k709[c] * gr_srgb_decode(o[c]);
        }
        CHECK(fabsf(o[0] - o[1]) < 2.0f / 255.0f && fabsf(o[2] - o[1]) < 2.0f / 255.0f, "the picked grey comes out grey");
        CHECK(fabsf(yin - yout) < 0.005f, "with its luminance");
        float temp, tint;
        const float gains[3] = { g.lv.wb_r, g.lv.wb_g, g.lv.wb_b };
        gr_balance_describe(gains, &temp, &tint);
        CHECK(temp > 0.0f, "a warm picture is balanced cooler");
    }
    CHECK(gr_grade_point_add(&P, s, GR_CURVES, 0.5f, 0.5f) == -1 && gr_grade_point_add(&P, 9999, GR_CURVE_MASTER, 0.5f, 0.5f) == -1,
          "no curve or no source: nothing changes");
    gr_prod_free(&P);
}

/* Histograms and scopes of a known picture: a red half and a grey half */
static void color_scopes(void) {
    enum { W = 64, H = 32 };
    static uint32_t px[W * H];
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) px[y * W + x] = x < W / 2 ? 0xFFFF0000u : 0xFF808080u;
    GrColorStats st;
    gr_color_stats(px, W * H, &st);
    CHECK(st.r[255] == W * H / 2 && st.r[128] == W * H / 2 && st.g[0] == W * H / 2, "the channel histograms count every pixel where it falls");
    float hue_total = 0.0f;
    const float red = st.hue[0] + st.hue[GR_CSCOPE_BINS - 1];
    for (int i = 0; i < GR_CSCOPE_BINS; ++i) hue_total += st.hue[i];
    CHECK(hue_total > 0.0f && red / hue_total > 0.99f, "the hue histogram holds the red and none of the grey");
    int sw, sh;
    gr_cscope_size(GR_CSCOPE_PARADE, &sw, &sh);
    uint32_t* out = (uint32_t*)malloc((size_t)sw * sh * 4);
    gr_cscope_size(GR_CSCOPE_WAVEFORM, &sw, &sh);
    gr_cscope_render(GR_CSCOPE_WAVEFORM, px, W, H, out);
    const int ry = sh - 1 - (int)(0.2126f * (sh - 1) + 0.5f), gy = sh - 1 - (int)(128.0f / 255.0f * (sh - 1) + 0.5f);
    CHECK((out[ry * sw + 10] >> 24) > 0 && (out[gy * sw + sw - 10] >> 24) > 0 && out[(sh / 2 - 40) * sw + 10] == 0,
          "the waveform puts each half at its luma, clear elsewhere");
    gr_cscope_render(GR_CSCOPE_VECTOR, px, W, H, out);
    CHECK((out[(sh / 2) * sw + sw / 2] >> 24) > 0, "grey falls in the vectorscope's middle");
    bool premul = true;
    for (int i = 0; i < sw * sh; ++i) {
        const uint32_t a = out[i] >> 24;
        if (((out[i] >> 16) & 255) > a || ((out[i] >> 8) & 255) > a || (out[i] & 255) > a) premul = false;
    }
    CHECK(premul, "scope images are premultiplied, to lie over the picture");
    free(out);
}

/* HDR's sums against their standards' published values */
static void hdr_math(void) {
    CHECK(fabsf(gr_pq_encode(100.0f) - 0.5081f) < 0.0005f && fabsf(gr_pq_encode(1000.0f) - 0.7518f) < 0.0005f &&
          fabsf(gr_pq_encode(10000.0f) - 1.0f) < 1e-5f && gr_pq_encode(0.0f) < 1e-5f, "PQ at 100, 1 000 and 10 000 nits (ST 2084)");
    bool round = true;
    for (float n = 0.01f; n <= 10000.0f; n *= 1.7f) round &= fabsf(gr_pq_decode(gr_pq_encode(n)) - n) <= n * 2e-3f + 1e-4f;
    CHECK(round, "PQ decodes what it encodes");
    CHECK(fabsf(gr_hlg_oetf(1.0f / 12.0f) - 0.5f) < 1e-5f && fabsf(gr_hlg_oetf(1.0f) - 1.0f) < 1e-3f &&
          fabsf(gr_hlg_inverse(gr_hlg_oetf(0.3f)) - 0.3f) < 1e-5f, "HLG at its joint and its top (BT.2100), and back");
    /* The tone map: untouched below the knee, never past the screen, never going back down */
    const float lw = gr_pq_encode(4000.0f);
    CHECK(fabsf(gr_eetf(gr_pq_encode(100.0f), 4000.0f, 400.0f) - gr_pq_encode(100.0f)) < 1e-6f, "the tone map leaves the shadows and mids alone");
    float prev = 0.0f, top = 0.0f;
    bool mono = true;
    for (int i = 0; i <= 1000; ++i) {
        const float e = gr_eetf(lw * i / 1000.0f, 4000.0f, 400.0f);
        mono &= e >= prev - 1e-6f;
        prev = e;
        top = fmaxf(top, e);
    }
    CHECK(mono && fabsf(gr_pq_decode(top) - 400.0f) < 2.0f, "the tone map rises all the way and ends at the screen's peak");
    CHECK(gr_eetf(0.6f, 400.0f, 1000.0f) == 0.6f, "a picture within the screen is not tone mapped");
    float c[3] = { 3000.0f, 1500.0f, 300.0f };
    gr_tonemap_rgb(c, 4000.0f, 400.0f);
    CHECK(fabsf(c[1] / c[0] - 0.5f) < 1e-4f && fabsf(c[2] / c[0] - 0.1f) < 1e-4f && c[0] <= 400.5f, "tone mapping keeps a colour's ratios (its hue)");
    float s[3];
    const float ref[3] = { GR_HDR_REF_NITS, GR_HDR_REF_NITS, GR_HDR_REF_NITS };
    gr_hdr_to_sdr(ref, 1000.0f, s);
    CHECK(s[0] > 0.70f && s[0] < 0.78f, "HDR reference white lands near 75% on an SDR screen (BT.2408)");
    const float p2020[3] = { 0.2f, 0.5f, 0.3f };
    float a[3], b[3];
    gr_bt2020_to_bt709(p2020, a);
    gr_bt709_to_bt2020(a, b);
    CHECK(fabsf(b[0] - p2020[0]) < 1e-4f && fabsf(b[1] - p2020[1]) < 1e-4f && fabsf(b[2] - p2020[2]) < 1e-4f, "BT.2020 and BT.709 there and back");
    const float w[3] = { 1, 1, 1 };
    gr_bt2020_to_bt709(w, a);
    CHECK(fabsf(a[0] - 1) < 1e-4f && fabsf(a[1] - 1) < 1e-4f && fabsf(a[2] - 1) < 1e-4f, "white stays white between gamuts");
    bool halves = true;
    const float hv[] = { 0.0f, 1.0f, -2.5f, 0.333f, 65504.0f, 6.1e-5f, 3.0e-6f, 12.5f };
    for (int i = 0; i < 8; ++i) halves &= fabsf(gr_half_to(gr_half_from(hv[i])) - hv[i]) <= fabsf(hv[i]) * 1e-3f + 6e-8f;
    CHECK(halves, "half floats there and back, subnormals too");
    /* HDR grading: the tables made for a PQ signal balance light, not codes */
    GrGrade g;
    gr_grade_default(&g);
    g.lv.wb_r = 0.5f;
    static float lut[GR_LUT_ROWS * GR_LUT_N];
    gr_grade_luts_pq(&g, lut);
    const int i100 = (int)(gr_pq_encode(1000.0f) * (GR_LUT_N - 1));
    const float out = gr_pq_decode(lut[i100]), in = gr_pq_decode((float)i100 / (GR_LUT_N - 1));
    CHECK(fabsf(out / in - 0.5f) < 0.01f, "on a PQ signal the white balance halves the light, as asked");
}

/* Tasks as timelines: steps at their moments, numbers moved over a duration along their curve */
static void timelines(void) {
    printf("Task timelines:\n");
    GrProduction P;
    gr_prod_init(&P);
    GrScene* sc = gr_scene_add(&P, L"Show", 1920, 1080, (GrRate){ 60, 1 });
    GrSource* s = gr_src_add(&P, GR_SRC_COLOR, L"Bug");
    const GrObjId sid = s->id;
    GrBank* b = gr_bank_add(&P, L"Program");
    const GrObjId bid = b->id;
    GrLayer* l = gr_layer_add(&P, sc, sid);
    const GrObjId lid = l->id;
    l->opacity = 1.0f;
    GrTask* t = gr_task_add(&P, L"Fade out");
    gr_task_step(t, GR_ACT_SET, L"Show/Bug", "opacity", L"0");
    t->steps.items[0].at_ms = 500.0f; t->steps.items[0].dur_ms = 1000.0f; t->steps.items[0].ease = GR_EASE_LINEAR;
    gr_task_step(t, GR_ACT_HIDE, L"Show/Bug", "", L"");
    t->steps.items[1].at_ms = 1500.0f;
    gr_task_step(t, GR_ACT_PREVIEW, L"Show", "", L"");       /* written last, at the start: sorted first */
    const GrObjId tid = t->id;
    CHECK(gr_task_length(t) == 1500.0f, "a task is as long as its last step's end");
    CHECK(gr_task_run(&P, tid, NULL, 0, MS(0)), "runs");
    l = gr_layer_get(gr_scene_get(&P, sc->id), lid, NULL);
    CHECK(gr_task_get(&P, tid)->steps.items[0].act == GR_ACT_PREVIEW && gr_bank_get(&P, bid)->preview == sc->id, "the step at 0 ms ran at once");
    gr_prod_tick(&P, MS(400));
    CHECK(l->opacity == 1.0f, "before its moment a move has not begun");
    gr_prod_tick(&P, MS(500));
    gr_prod_tick(&P, MS(1000));
    CHECK(fabsf(l->opacity - 0.5f) < 1e-4f, "half way through a linear move, half way there");
    float at = 0.0f;
    CHECK(gr_task_running(&P, tid, MS(1000), &at) && fabsf(at - 1000.0f) < 0.01f, "where a running task is");
    gr_prod_tick(&P, MS(1600));
    CHECK(l->opacity == 0.0f && !l->visible, "a move lands exactly on its value; a later step runs at its moment");
    CHECK(!gr_prod_moving(&P), "nothing left moving at the end");
    /* An eased move: still at both ends, half way in the middle */
    GrStep* st = &gr_task_get(&P, tid)->steps.items[1];
    st->ease = GR_EASE_INOUT; st->value[0] = L'1'; st->value[1] = 0;
    CHECK(fabsf(gr_ease(GR_EASE_INOUT, 0.5f) - 0.5f) < 1e-6f && gr_ease(GR_EASE_INOUT, 0.1f) < 0.1f && gr_ease(GR_EASE_INOUT, 0.9f) > 0.9f, "ease in and out: slow at both ends");
    /* A relative move, and a stop half way */
    l->opacity = 0.2f;
    GrTask* r = gr_task_add(&P, L"Up");
    gr_task_step(r, GR_ACT_SET, L"Show/Bug", "opacity", L"+=0.6");
    r->steps.items[0].dur_ms = 200.0f;
    const GrObjId rid = r->id;
    gr_task_run(&P, rid, NULL, 0, MS(2000));
    l = gr_layer_get(gr_scene_get(&P, sc->id), lid, NULL);
    gr_prod_tick(&P, MS(2100));
    CHECK(fabsf(l->opacity - 0.5f) < 1e-4f, "a relative move counts from where the number was");
    gr_task_stop(&P, rid);
    gr_prod_tick(&P, MS(2300));
    CHECK(fabsf(l->opacity - 0.5f) < 1e-4f && !gr_prod_moving(&P), "stopped, a move stays where it was");
    /* Older tasks: waits become moments */
    GrTask* o = gr_task_add(&P, L"Old");
    gr_task_step(o, GR_ACT_SHOW, L"Show/Bug", "", L"");
    gr_task_step(o, GR_ACT_WAIT, L"", "", L"250");
    gr_task_step(o, GR_ACT_HIDE, L"Show/Bug", "", L"");
    gr_task_step(o, GR_ACT_WAIT, L"", "", L"100");
    gr_task_step(o, GR_ACT_SHOW, L"Show/Bug", "", L"");
    gr_task_sort(o);
    CHECK(o->steps.count == 3 && o->steps.items[1].at_ms == 250.0f && o->steps.items[2].at_ms == 350.0f, "an older task's waits become its steps' moments");
    /* Saved and read back with moments, durations and curves */
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"gr_scenetest_tl.greedy");
    CHECK(gr_prod_save(&P, path), "saved");
    GrProduction Q;
    gr_prod_init(&Q);
    CHECK(gr_prod_load(&Q, path), "loaded");
    const GrTask* q = gr_task_find(&Q, L"Fade out");
    CHECK(q && q->steps.count == 3 && q->steps.items[1].at_ms == 500.0f && q->steps.items[1].dur_ms == 1000.0f && q->steps.items[1].ease == GR_EASE_INOUT, "moments, durations and curves come back");
    DeleteFileW(path);
    gr_prod_free(&Q);
    /* 1 000 moves at once, ticked like a 60 Hz loop */
    for (int i = 0; i < 1000; ++i) {
        wchar_t n[32];
        swprintf(n, 32, L"M%d", i);
        GrSource* m = gr_src_add(&P, GR_SRC_COLOR, n);
        gr_layer_add(&P, gr_scene_get(&P, sc->id), m->id);
    }
    GrTask* many = gr_task_add(&P, L"Many");
    for (int i = 0; i < 1000; ++i) {
        wchar_t n[48];
        swprintf(n, 48, L"Show/M%d", i);
        gr_task_step(many, GR_ACT_SET, n, "x", L"+=500");
        many->steps.items[many->steps.count - 1].dur_ms = 1000.0f;
        many->steps.items[many->steps.count - 1].ease = GR_EASE_INOUT;
    }
    const GrObjId mid = many->id;
    int64_t c0 = gr_clock_ticks();
    gr_task_run(&P, mid, NULL, 0, MS(10000));
    int ticks = 0;
    for (GrTime now = MS(10000); gr_prod_moving(&P) && ticks < 200; now += MS(16.7), ++ticks) gr_prod_tick(&P, now);
    printf("  1 000 eased moves: %.3f ms a 60 Hz tick (%d ticks)\n", gr_clock_ticks_ms(gr_clock_ticks() - c0) / ticks, ticks);
    CHECK(!gr_prod_moving(&P), "every move ended");
    gr_prod_free(&P);
}

/* Layouts: cells inside the margins, apart by the gap, pictures kept to their shape or filling with even crops */
static GrStep mk(GrActKind act, const wchar_t* target, const char* prop, const wchar_t* value, float at, float dur) {
    GrStep s;
    memset(&s, 0, sizeof s);
    s.act = act;
    wcsncpy(s.target, target, 95);
    strncpy(s.prop, prop, 23);
    wcsncpy(s.value, value, 159);
    s.at_ms = at;
    s.dur_ms = dur;
    return s;
}

static void taskedits(void) {
    printf("Task timelines, edited:\n");
    GrProduction P;
    gr_prod_init(&P);
    const GrObjId id = gr_task_add(&P, L"Open")->id;
    GrStep s = mk(GR_ACT_SHOW, L"Main/Logo", "", L"", 2000, 0);
    CHECK(gr_task_add_at(&P, id, &s) == 0, "the first step");
    s = mk(GR_ACT_CUT, L"", "", L"", 500, 0);
    CHECK(gr_task_add_at(&P, id, &s) == 0, "an earlier step goes before it");
    s = mk(GR_ACT_SET, L"Main/Logo", "opacity", L"1", 2000, 800);
    const int fade = gr_task_add_at(&P, id, &s);
    CHECK(fade == 2, "a step at the same moment goes after those already there");
    int i = gr_task_retime(&P, id, fade, 100, 800);
    GrTask* t = gr_task_get(&P, id);
    CHECK(i == 0 && t->steps.items[0].act == GR_ACT_SET && t->steps.items[0].at_ms == 100.0f, "retimed: found again where it went");
    i = gr_task_retime(&P, id, i, -50, -10);
    CHECK(t->steps.items[i].at_ms == 0.0f && t->steps.items[i].dur_ms == 0.0f, "no moment before the start, no negative duration");
    int lane_of[8];
    wchar_t labels[8][64];
    const int n = gr_task_lanes(t, lane_of, labels, 8);
    CHECK(n == 3, "three lanes: logo opacity, switcher, logo visibility");
    CHECK(lane_of[0] != lane_of[1] && lane_of[1] != lane_of[2] && lane_of[0] != lane_of[2], "each step in its own thing's lane");
    s = mk(GR_ACT_HIDE, L"Main/Logo", "", L"", 5000, 0);
    i = gr_task_add_at(&P, id, &s);
    int lane2[8];
    gr_task_lanes(t, lane2, labels, 8);
    CHECK(lane2[i] == lane2[2], "showing and hiding a layer share a lane");
    CHECK(gr_step_cat(&t->steps.items[i]) == GR_CAT_LAYERS && gr_step_cat(&t->steps.items[1]) == GR_CAT_SWITCHER, "categories");
    GrStep g = mk(GR_ACT_SET, L"Main/Mic", "gain_db", L"-60", 0, 2000);
    CHECK(gr_step_cat(&g) == GR_CAT_SOUND, "a gain move is sound");
    wchar_t sum[120];
    gr_step_summary(&g, sum, 120);
    CHECK(wcsstr(sum, L"-60") && wcsstr(sum, L"2"), "the summary says where to and how long (its lane names the property)");
    const uint32_t before = P.version;
    gr_task_remove_step(&P, id, 0);
    CHECK(t->steps.count == 3 && P.version != before, "removed, and the production marked changed");
    gr_prod_free(&P);
}

static void layouts(void) {
    printf("Layouts:\n");
    GrCell c[16];
    int n = gr_layout_cells(GR_LAYOUT_SIDE, 2, 1920, 1080, 0.05f, 0.02f, c, 16);
    CHECK(n == 2 && fabsf(c[0].x - 54.0f) < 0.01f && fabsf(c[1].x + c[1].w - (1920.0f - 54.0f)) < 0.01f && fabsf(c[1].x - (c[0].x + c[0].w) - 21.6f) < 0.01f,
          "side by side: inside the title-safe margins, the gap between them");
    n = gr_layout_cells(GR_LAYOUT_GRID, 9, 1920, 1080, 0.0f, 0.0f, c, 16);
    CHECK(n == 9 && fabsf(c[4].x - 640.0f) < 0.01f && fabsf(c[4].y - 360.0f) < 0.01f, "nine pictures: a 3 x 3 grid");
    n = gr_layout_cells(GR_LAYOUT_GRID, 5, 1920, 1080, 0.0f, 0.0f, c, 16);
    CHECK(n == 5 && fabsf(c[3].x - 320.0f) < 0.01f, "five: 3 + 2, the short row centred");
    n = gr_layout_cells(GR_LAYOUT_PIP_BR, 2, 1920, 1080, 0.05f, 0.02f, c, 16);
    CHECK(n == 2 && c[0].w == 1920.0f && fabsf(c[1].x + c[1].w - 1866.0f) < 0.01f && fabsf(c[1].y + c[1].h - 1026.0f) < 0.01f, "inset: the main full, the inset in its corner inside the margin");
    float cx, cy;
    GrCell f = gr_layout_fit((GrCell){ 0, 0, 960, 1080 }, 16.0f / 9.0f, false, &cx, &cy);
    CHECK(fabsf(f.w - 960.0f) < 0.01f && fabsf(f.h - 540.0f) < 0.01f && fabsf(f.y - 270.0f) < 0.01f, "fitted: kept to its shape, centred");
    f = gr_layout_fit((GrCell){ 0, 0, 960, 1080 }, 16.0f / 9.0f, true, &cx, &cy);
    CHECK(f.w == 960.0f && fabsf(cx - (1.0f - (960.0f / 1080.0f) / (16.0f / 9.0f)) * 0.5f) < 1e-5f && cy == 0.0f, "filled: the cell kept, the picture cut evenly at the sides");
    /* On a scene: picture layers placed, a title left where it was */
    GrProduction P;
    gr_prod_init(&P);
    GrScene* sc = gr_scene_add(&P, L"Talk", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId scid = sc->id;
    for (int i = 0; i < 3; ++i) {
        wchar_t nm[16];
        swprintf(nm, 16, L"Cam %d", i + 1);
        GrSource* s = gr_src_add(&P, GR_SRC_DEVICE, nm);
        s->w = 1920; s->h = 1080;
        gr_layer_add(&P, gr_scene_get(&P, scid), s->id);
    }
    GrSource* t = gr_src_add(&P, GR_SRC_TITLE, L"Name");
    GrLayer* tl = gr_layer_add(&P, gr_scene_get(&P, scid), t->id);
    tl->x = 100; tl->y = 800;
    const int placed = gr_layout_apply(&P, gr_scene_get(&P, scid), GR_LAYOUT_MAIN_RIGHT, 0.05f, 0.02f, false);
    sc = gr_scene_get(&P, scid);
    CHECK(placed == 3 && sc->layers.items[0].w > sc->layers.items[1].w * 2.0f && sc->layers.items[1].x > sc->layers.items[0].x + sc->layers.items[0].w, "main and column: the first camera large, the others to its right");
    CHECK(sc->layers.items[3].x == 100.0f && sc->layers.items[3].y == 800.0f, "the title is not a picture: left where it was");
    /* Guides are saved with their scene */
    GrGuide g = { true, 960.0f };
    gr_vec_push(&sc->guides, g);
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"gr_scenetest_lay.greedy");
    gr_prod_save(&P, path);
    GrProduction Q;
    gr_prod_init(&Q);
    gr_prod_load(&Q, path);
    const GrScene* q = gr_scene_find(&Q, L"Talk");
    CHECK(q && q->guides.count == 1 && q->guides.items[0].vertical && q->guides.items[0].at == 960.0f && q->layers.count == 4, "guides come back with their scene");
    DeleteFileW(path);
    gr_prod_free(&Q);
    gr_prod_free(&P);
}

/* ---- Design elements, parameters, live and preparation (docs/design.md) ---- */

static bool look_names(void* ctx, const wchar_t* n, int len, wchar_t* out, int cap) {
    (void)ctx;
    static const wchar_t* const k[][2] = { { L"team", L"home" }, { L"name", L"Ana" }, { L"i", L"3" }, { L"score", L"2" } };
    for (size_t j = 0; j < sizeof k / sizeof *k; ++j)
        if ((int)wcslen(k[j][0]) == len && !wcsncmp(k[j][0], n, (size_t)len)) { swprintf(out, (size_t)cap, L"%ls", k[j][1]); return true; }
    return false;
}

static bool ev(const wchar_t* in, const wchar_t* want) {
    wchar_t out[256];
    gr_expr_eval(in, look_names, NULL, out, 256, NULL);
    if (wcscmp(out, want)) printf("    %ls gave \"%ls\", not \"%ls\"\n", in, out, want);
    return !wcscmp(out, want);
}

static void expressions(void) {
    printf("Expressions:\n");
    CHECK(ev(L"Goal for {upper(name)}!", L"Goal for ANA!"), "a parameter in a text, through a function");
    CHECK(ev(L"{i * 120 + 10}", L"370"), "arithmetic on a number");
    CHECK(ev(L"{team | home: #E33, away: #36F, else: #888}", L"#E33"), "an option mapped to a value");
    CHECK(ev(L"{team | away: #36F, else: #888}", L"#888"), "and to the value for everything else");
    CHECK(ev(L"{score > 2 ? 'win' : 'not yet'}", L"not yet"), "a comparison choosing");
    CHECK(ev(L"{pad(i, 3)} {fixed(score / 3, 2)} {round(2.567, 1)}", L"003 0.67 2.6"), "padding and decimals");
    CHECK(ev(L"{{literal}}", L"{literal}"), "doubled braces are braces");
    CHECK(ev(L"{nmae}", L"nmae"), "an unknown name stands for itself, so a slip shows");
    wchar_t out[64], err[64];
    CHECK(!gr_expr_eval(L"a {(1+2} b", look_names, NULL, out, 64, err) && !wcscmp(out, L"a ? b") && err[0], "a malformed expression shows ? and says why");
    CHECK(!gr_expr_eval(L"{((((((((((((((((((((((((((((((((((1))))))))))))))))))))))))))))))))))}", NULL, NULL, out, 64, NULL), "nesting is bounded");
}

static const GrDrawItem* item_of(const GrDrawList* l, GrObjId layer, size_t from) {
    for (size_t i = from; i < l->count; ++i) if (l->items[i].op == GR_OP_ITEM && l->items[i].layer == layer) return &l->items[i];
    return NULL;
}

static void design(void) {
    printf("Design elements (tree, bindings, repeats, clipping, saving):\n");
    GrProduction P;
    gr_prod_init(&P);
    GrScene* sc = gr_scene_add(&P, L"Graphics", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId scid = sc->id;
    /* A lower third: a group with a parameter, a bar and a name bound to it */
    const GrObjId bar = gr_layer_add_kind(&P, sc, GR_LK_RECT, 0, 100, 800, 900, 140)->id;
    const GrObjId txt = gr_layer_add_kind(&P, sc, GR_LK_TEXT, 0, 130, 820, 800, 100)->id;
    const GrObjId ids[2] = { bar, txt };
    GrLayer* g = gr_layer_group(&P, sc, ids, 2);
    CHECK(g && g->kind == GR_LK_GROUP && fabsf(g->x - 100.0f) < 1e-4f && fabsf(g->w - 900.0f) < 1e-4f, "two layers grouped: the group spans them");
    const GrObjId gid = g ? g->id : 0;
    GrLayer* t = gr_layer_get(sc, txt, NULL);
    CHECK(t && t->parent == gid && fabsf(t->x - 30.0f) < 1e-4f && fabsf(t->y - 20.0f) < 1e-4f, "their places are now in the group's space");
    gr_param_set(&P, GR_OBJ_LAYER, gid, &g->params, L"name", L"Ana Pérez");
    gr_param_set(&P, GR_OBJ_LAYER, gid, &g->params, L"team", L"away");
    gr_layer_bind(&P, t, "text", L"{upper(name)}");
    GrLayer* b = gr_layer_get(sc, bar, NULL);
    gr_layer_bind(&P, b, "fill.color", L"{team | home: #E33, away: #36F}");
    CHECK(!gr_layer_bind(&P, b, "parent", L"{x}"), "where a layer is can't be bound");
    GrDrawList L = { 0 };
    gr_scene_flatten(&P, scid, &L);
    const GrDrawItem* ti = item_of(&L, txt, 0), *bi = item_of(&L, bar, 0);
    CHECK(ti && ti->look && ti->look->text && !wcscmp(ti->look->text, L"ANA PÉREZ"), "a text drawn from its group's parameter");
    CHECK(t->text && !wcscmp(t->text, L"Text"), "while the layer keeps its own text");
    CHECK(bi && bi->look->fill.color == 0xFF3366FFu, "a colour mapped from an option (#36F)");
    CHECK(ti && fabsf(ti->m[4] - 130.0f) < 1e-3f && fabsf(ti->m[5] - 820.0f) < 1e-3f, "placed through the group onto the canvas");
    /* Turned: the group's rotation carries its content about the group's centre */
    g = gr_layer_get(sc, gid, NULL);
    g->rot = 90.0f;
    gr_scene_flatten(&P, scid, &L);
    ti = item_of(&L, txt, 0);
    CHECK(ti && fabsf(ti->rot - 90.0f) < 1e-3f, "a turned group turns what is in it");
    g->rot = 0.0f;
    /* A repeat: one row designed once, drawn per entry, each knowing its number */
    g->repeat = 3;
    g->repeat_dy = -160.0f;
    gr_layer_bind(&P, t, "text", L"Row {i + 1} of {n}");
    gr_scene_flatten(&P, scid, &L);
    size_t rows = 0;
    bool texts_ok = true, places_ok = true;
    for (size_t i = 0; i < L.count; ++i) {
        const GrDrawItem* it = &L.items[i];
        if (it->op != GR_OP_ITEM || it->layer != txt) continue;
        wchar_t want[32];
        swprintf(want, 32, L"Row %zu of 3", rows + 1);
        texts_ok &= it->look->text && !wcscmp(it->look->text, want);
        places_ok &= fabsf(it->m[5] - (820.0f - 160.0f * (float)rows)) < 1e-3f;
        rows++;
    }
    CHECK(rows == 3 && texts_ok, "repeated three times, each copy with its own number, bottom to top");
    CHECK(places_ok, "each copy moved by the step");
    gr_param_set(&P, GR_OBJ_LAYER, gid, &gr_layer_get(sc, gid, NULL)->params, L"count", L"5");
    gr_layer_bind(&P, gr_layer_get(sc, gid, NULL), "repeat", L"{count}");
    gr_scene_flatten(&P, scid, &L);
    rows = 0;
    for (size_t i = 0; i < L.count; ++i) rows += L.items[i].op == GR_OP_ITEM && L.items[i].layer == txt;
    CHECK(rows == 5, "the count from the group's own parameter");
    g = gr_layer_get(sc, gid, NULL);
    gr_layer_bind(&P, g, "repeat", NULL);
    g->repeat = 1;
    /* Opacity on a group: its content composed apart, between BEGIN and END */
    g->opacity = 0.5f;
    gr_scene_flatten(&P, scid, &L);
    CHECK(L.count >= 4 && L.items[0].op == GR_OP_BEGIN && L.items[0].layer == gid && L.items[L.count - 1].op == GR_OP_END &&
          fabsf(L.items[0].opacity - 0.5f) < 1e-6f, "a group at half opacity is drawn apart and composed as one");
    g->opacity = 1.0f;
    gr_scene_flatten(&P, scid, &L);
    bool marks = false;
    for (size_t i = 0; i < L.count; ++i) marks |= L.items[i].op != GR_OP_ITEM;
    CHECK(!marks, "a plain group needs nothing apart");
    /* A clipping mask: a gradient clipped to the bar's shape */
    GrLayer* grad = gr_layer_add_kind(&P, sc, GR_LK_RECT, gid, 0, 0, 900, 140);
    const GrObjId gradid = grad->id;
    grad->fill.kind = GR_PAINT_LINEAR;
    grad->clipped = true;
    gr_layer_place(&P, sc, gradid, gid, bar);                /* just above the bar */
    gr_scene_flatten(&P, scid, &L);
    size_t at = 0;
    while (at < L.count && !(L.items[at].op == GR_OP_BEGIN && (L.items[at].flags & GR_ITEM_SET))) at++;
    CHECK(at + 3 < L.count && L.items[at].layer == bar && L.items[at + 1].layer == bar && (L.items[at + 1].flags & GR_ITEM_BASE) &&
          L.items[at + 2].layer == gradid && (L.items[at + 2].flags & GR_ITEM_CLIPPED) && L.items[at + 3].op == GR_OP_END,
          "a clipped layer comes in a set over its base: begin, base, clipped, end");
    /* Ungrouping puts the content back where it was on the canvas */
    gr_layer_ungroup(&P, sc, gid);
    t = gr_layer_get(sc, txt, NULL);
    CHECK(!gr_layer_get(sc, gid, NULL) && t && !t->parent && fabsf(t->x - 130.0f) < 1e-3f, "ungrouped: back in the scene's space");
    const GrObjId again[3] = { bar, gradid, txt };
    g = gr_layer_group(&P, sc, again, 3);
    const GrObjId gid2 = g->id;
    GrLayer* dup = gr_layer_duplicate(&P, sc, gid2);
    size_t inside = 0;
    for (size_t i = 0; i < sc->layers.count; ++i) inside += sc->layers.items[i].parent == dup->id;
    CHECK(dup && dup->kind == GR_LK_GROUP && inside == 3, "a group duplicated with all it holds");
    const size_t before = sc->layers.count;
    gr_layer_remove(&P, sc, dup->id);
    CHECK(sc->layers.count == before - 4, "a group removed with everything in it");
    /* A nested scene given its own value for a parameter */
    GrScene* lt = gr_scene_add(&P, L"Lower third", 1920, 200, (GrRate){ 50, 1 });
    const GrObjId ltid = lt->id;
    gr_param_set(&P, GR_OBJ_SCENE, ltid, &lt->params, L"who", L"Nobody");
    GrLayer* who = gr_layer_add_kind(&P, lt, GR_LK_TEXT, 0, 0, 0, 800, 100);
    const GrObjId whoid = who->id;
    gr_layer_bind(&P, who, "text", L"{who}");
    GrSource* ls = gr_src_add(&P, GR_SRC_SCENE, L"Lower third");
    ls->scene = ltid;
    sc = gr_scene_get(&P, scid);
    GrLayer* nest = gr_layer_add(&P, sc, ls->id);
    gr_param_set(&P, GR_OBJ_LAYER, nest->id, &nest->params, L"who", L"Luis");
    gr_scene_flatten(&P, scid, &L);
    const GrDrawItem* wi = item_of(&L, whoid, 0);
    CHECK(wi && wi->look->text && !wcscmp(wi->look->text, L"Luis"), "a nested scene shows the value its layer gives");
    gr_scene_flatten(&P, ltid, &L);
    wi = item_of(&L, whoid, 0);
    CHECK(wi && wi->look->text && !wcscmp(wi->look->text, L"Nobody"), "and its own value on its own");
    /* A task sets a parameter like any property */
    GrTask* tk = gr_task_add(&P, L"Name it");
    gr_task_step(tk, GR_ACT_SET, L"Graphics/Lower third", "param.who", L"Marta");
    gr_task_run(&P, tk->id, NULL, 0, 0);
    sc = gr_scene_get(&P, scid);
    CHECK(!wcscmp(gr_param_get(&sc->layers.items[sc->layers.count - 1].params, L"who"), L"Marta"), "a task sets a parameter");
    /* Saved and read back as it was */
    sc = gr_scene_get(&P, scid);
    GrLayer* star = gr_layer_add_kind(&P, sc, GR_LK_PATH, 0, 10, 10, 100, 100);
    const GrObjId starid = star->id;
    const GrPathPt pts[3] = { { 0.5f, 0, 0, 0, 0, 0, GR_PT_MOVE }, { 1, 1, -0.1f, 0, 0.1f, 0, GR_PT_SMOOTH }, { 0, 1, 0, 0, 0, 0, GR_PT_CLOSE } };
    for (int k = 0; k < 3; ++k) gr_vec_push(&star->pts, pts[k]);
    star->fill.kind = GR_PAINT_RADIAL;
    star->fill.stops = 3;
    star->fill.stop[1] = (GrStop){ 0.25f, 0xFF102030u };
    star->stroke.paint.kind = GR_PAINT_SOLID;
    star->fx[GR_FX_SHADOW].on = true;
    CHECK(gr_proc_add(&P, star, GR_PROC_BLUR) == 0 && gr_proc_add(&P, star, GR_PROC_CHROMA) == 1 && gr_proc_add(&P, star, GR_PROC_COLOR) == 2, "processing put in cascade");
    star->proc[0].v[0] = 33.0f;
    star->proc[1].on = false;
    star->proc[1].c[0] = 0xFF10C020u;
    gr_proc_move(&P, star, 2, 0);
    CHECK(star->proc[0].kind == GR_PROC_COLOR && star->proc[1].kind == GR_PROC_BLUR && star->proc[1].v[0] == 33.0f && star->proc[2].kind == GR_PROC_CHROMA, "and put in another order");
    gr_layer_set_text(&P, gr_layer_get(sc, txt, NULL), L"Line one\nLine two, longer than any fixed field would ever have held it, and then some more to be sure of it");
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"gr_designtest.greedy");
    size_t len1 = 0, len2 = 0;
    char* t1 = gr_prod_text(&P, &len1);
    CHECK(gr_prod_save(&P, path), "saved");
    GrProduction Q;
    gr_prod_init(&Q);
    CHECK(gr_prod_load(&Q, path), "read back");
    char* t2 = gr_prod_text(&Q, &len2);
    CHECK(t1 && t2 && len1 == len2 && !memcmp(t1, t2, len1), "byte for byte the same production");
    GrScene* qs = gr_scene_get(&Q, scid);
    const GrLayer* qstar = gr_layer_get(qs, starid, NULL);
    CHECK(qstar && qstar->pts.count == 3 && qstar->pts.items[1].ix == -0.1f && qstar->fill.stop[1].color == 0xFF102030u && qstar->fx[GR_FX_SHADOW].on,
          "a path's points, a gradient's stops and a shadow kept");
    CHECK(qstar && gr_proc_count(qstar) == 3 && qstar->proc[0].kind == GR_PROC_COLOR && qstar->proc[1].v[0] == 33.0f && qstar->proc[1].on && !qstar->proc[2].on && qstar->proc[2].c[0] == 0xFF10C020u,
          "its processing kept: the order, the values, what is off");
    GrLayer* ql = gr_layer_get(qs, starid, NULL);
    if (ql) {
        gr_proc_remove(&Q, ql, 0);
        CHECK(gr_proc_count(ql) == 2 && ql->proc[0].kind == GR_PROC_BLUR && ql->proc[2].kind == GR_PROC_NONE, "one taken away: the rest close up");
        while (gr_proc_add(&Q, ql, GR_PROC_INVERT) >= 0) {}
        CHECK(gr_proc_count(ql) == GR_PROCS && gr_proc_dup(&Q, ql, 0) == -1, "no more than it can hold");
        {
            GrLayer two = *ql;
            memset(&two.proc[2], 0, sizeof two.proc[0] * (GR_PROCS - 2));
            CHECK(gr_proc_dup(&Q, &two, 0) == 1 && gr_proc_count(&two) == 3 && two.proc[0].v[0] == 33.0f && two.proc[1].kind == GR_PROC_BLUR && two.proc[1].v[0] == 33.0f && two.proc[2].kind == ql->proc[1].kind,
                  "one duplicated goes right after itself, with its settings");
        }
        GrLayer* dup = gr_layer_duplicate(&Q, qs, starid);
        CHECK(dup && gr_proc_count(dup) == GR_PROCS && dup->proc[0].v[0] == 33.0f, "a copy of the layer has them too");
    }
    free(t1); free(t2);
    DeleteFileW(path);
    gr_prod_free(&Q);
    gr_drawlist_free(&L);
    gr_prod_free(&P);
}

static void preparation(void) {
    printf("Live and preparation:\n");
    GrProduction P;
    gr_prod_init(&P);
    GrScene* sc = gr_scene_add(&P, L"Studio", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId scid = sc->id;
    const GrObjId box = gr_layer_add_kind(&P, sc, GR_LK_RECT, 0, 0, 0, 100, 100)->id;
    const GrObjId grp = gr_layer_add_kind(&P, sc, GR_LK_GROUP, 0, 500, 500, 400, 200)->id;
    const GrObjId kid = gr_layer_add_kind(&P, sc, GR_LK_ELLIPSE, grp, 10, 10, 50, 50)->id;
    GrBank* bk = gr_bank_add(&P, L"Program");
    gr_bank_program(&P, bk, scid);
    GrScene* d = gr_scene_draft(&P, scid, true);
    CHECK(d && d->draft_of == scid && d->layers.count == 3 && !gr_scene_pending(&P, scid), "a draft made as a copy, nothing pending");
    CHECK(gr_scene_find(&P, L"Studio") && gr_scene_find(&P, L"Studio")->id == scid, "the scene's name still finds the scene, not its draft");
    const GrObjId dbox = d->layers.items[0].id;
    d->layers.items[0].x = 300.0f;
    GrLayer* dk = NULL;
    for (size_t i = 0; i < d->layers.count; ++i) if (d->layers.items[i].origin == kid) dk = &d->layers.items[i];
    CHECK(dk && dk->parent && dk->parent != grp && gr_layer_get(d, dk->parent, NULL)->origin == grp, "the draft's groups hold the draft's copies");
    gr_layer_add_kind(&P, d, GR_LK_TEXT, 0, 0, 900, 600, 100);
    sc = gr_scene_get(&P, scid);
    CHECK(gr_layer_get(sc, box, NULL)->x == 0.0f && sc->layers.count == 3, "editing the draft leaves the scene on air as it is");
    CHECK(gr_scene_pending(&P, scid), "and something is pending");
    CHECK(gr_scene_send(&P, scid), "sent to live");
    sc = gr_scene_get(&P, scid);
    GrLayer* lb = gr_layer_get(sc, box, NULL);
    GrLayer* lk = gr_layer_get(sc, kid, NULL);
    CHECK(lb && lb->x == 300.0f && sc->layers.count == 4, "the scene now has the draft's content, in one change");
    CHECK(lk && lk->parent == grp, "its layers kept their ids, groups included");
    CHECK(!gr_scene_pending(&P, scid), "nothing pending after sending");
    d = gr_scene_draft(&P, scid, false);
    CHECK(d && gr_layer_get(d, dbox, NULL), "the draft stays as it was, the selection in it still good");
    d->layers.items[0].x = 999.0f;
    gr_scene_discard(&P, scid);
    d = gr_scene_draft(&P, scid, false);
    CHECK(d && d->layers.count == 4 && d->layers.items[0].x == 300.0f && !gr_scene_pending(&P, scid), "discarded: the draft is the scene again");
    GrSource* nest = gr_src_add(&P, GR_SRC_SCENE, L"Self");
    nest->scene = scid;
    CHECK(!gr_layer_add(&P, d, nest->id), "a draft can't take in the scene it prepares");
    gr_scene_remove(&P, scid);
    CHECK(!gr_scene_draft(&P, scid, false), "a scene removed takes its draft with it");
    gr_prod_free(&P);
}

/* Arranging: the tree as a list, picking, drawing boxes, dropping in the tree, aligning */
static void arrange(void) {
    printf("Arranging (tree, picking, boxes, dropping, aligning):\n");
    GrProduction P;
    gr_prod_init(&P);
    GrScene* sc = gr_scene_add(&P, L"Stage", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId scid = sc->id;
    const GrObjId a = gr_layer_add_kind(&P, sc, GR_LK_RECT, 0, 100, 100, 200, 100)->id;
    const GrObjId b = gr_layer_add_kind(&P, sc, GR_LK_ELLIPSE, 0, 500, 300, 100, 100)->id;
    const GrObjId c = gr_layer_add_kind(&P, sc, GR_LK_RECT, 0, 900, 600, 300, 50)->id;
    const GrObjId ids[2] = { a, b };
    sc = gr_scene_get(&P, scid);
    const GrObjId grp = gr_layer_group(&P, sc, ids, 2)->id;
    sc = gr_scene_get(&P, scid);
    /* rows: top first (the group took its layers' place, under the third), the group open with its two, the top of them first */
    GrLayerRow rows[16];
    size_t n = gr_arrange_rows(sc, NULL, 0, rows, 16);
    const GrObjId order[4] = { sc->layers.items[rows[0].index].id, n > 1 ? sc->layers.items[rows[1].index].id : 0,
                               n > 2 ? sc->layers.items[rows[2].index].id : 0, n > 3 ? sc->layers.items[rows[3].index].id : 0 };
    CHECK(n == 4 && order[0] == c && order[1] == grp && order[2] == b && order[3] == a && rows[2].depth == 1 && rows[0].depth == 0 && rows[1].group && rows[1].kids,
          "the tree as a list: top first, a group followed by what it holds, indented");
    n = gr_arrange_rows(sc, &grp, 1, rows, 16);
    CHECK(n == 2 && !rows[1].open, "a closed group hides what it holds");
    /* where things are, through a turned group */
    GrLayer* g = gr_layer_get(sc, grp, NULL);
    gr_prop_set_num(&P, GR_OBJ_LAYER, g, gr_prop_find(GR_OBJ_LAYER, "rot"), 90.0);
    GrRectF bb = gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL));
    float m[6];
    gr_arrange_matrix(sc, gr_layer_get(sc, a, NULL), m);
    GrDrawList L = { 0 };
    gr_scene_plan(&P, scid, &L);
    const GrDrawItem* ai = item_of(&L, a, 0);
    bool same = ai != NULL;
    for (int i = 0; i < 6 && same; ++i) same = fabsf(ai->m[i] - m[i]) < 1e-3f;
    CHECK(same, "a layer's place on the canvas, through a turned group, as the renderer has it");
    CHECK(fabsf(bb.w - 100.0f) < 1e-3f && fabsf(bb.h - 200.0f) < 1e-3f, "its box turned with the group");
    /* picking: the topmost under a point, through turns */
    const float px = m[0] * 100.0f + m[2] * 50.0f + m[4], py = m[1] * 100.0f + m[3] * 50.0f + m[5];
    const GrObjId got = gr_arrange_pick(&L, px, py, 0.0f);
    CHECK(got == a || got == grp, "the layer under a point found through its turned group");
    CHECK(gr_arrange_pick(&L, 1910.0f, 5.0f, 0.0f) == 0 && gr_arrange_pick(&L, 1050.0f, 625.0f, 0.0f) == c, "nothing where nothing is; the top layer where it is");
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(sc, grp, NULL), gr_prop_find(GR_OBJ_LAYER, "rot"), 0.0);
    /* boxes drawn with a tool */
    GrRectF r = gr_arrange_box(100, 100, 40, 160, false, false);
    CHECK(r.x == 40 && r.y == 100 && r.w == 60 && r.h == 60, "a box dragged up-left from its first corner");
    r = gr_arrange_box(100, 100, 130, 110, true, true);
    CHECK(r.x == 70 && r.y == 70 && r.w == 60 && r.h == 60, "square and from the centre");
    /* dropping: out of the group, above the top; its place on the canvas kept */
    GrRectF before = gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL));
    CHECK(gr_arrange_drop(&P, sc, a, c, GR_DROP_ABOVE), "a layer dropped above another");
    GrLayer* al = gr_layer_get(sc, a, NULL);
    GrRectF after = gr_arrange_bounds(sc, al);
    n = gr_arrange_rows(sc, NULL, 0, rows, 16);
    CHECK(al->parent == 0 && sc->layers.items[rows[0].index].id == a && fabsf(after.x - before.x) < 1e-3f && fabsf(after.y - before.y) < 1e-3f,
          "out of its group, on top, where it was on the canvas");
    CHECK(gr_arrange_drop(&P, sc, a, grp, GR_DROP_INTO) && gr_layer_get(sc, a, NULL)->parent == grp, "dropped into a group");
    n = gr_arrange_rows(sc, NULL, 0, rows, 16);
    CHECK(n == 4 && sc->layers.items[rows[1].index].id == grp && sc->layers.items[rows[2].index].id == a, "on top of what the group holds");
    CHECK(gr_arrange_drop(&P, sc, c, b, GR_DROP_BELOW) && gr_layer_get(sc, c, NULL)->parent == grp, "dropped below a layer inside a group: into the group");
    n = gr_arrange_rows(sc, NULL, 0, rows, 16);
    CHECK(n == 4 && sc->layers.items[rows[3].index].id == c, "below it");
    CHECK(!gr_arrange_drop(&P, sc, grp, a, GR_DROP_ABOVE), "a group can't go inside itself");
    /* aligning */
    gr_arrange_drop(&P, sc, a, grp, GR_DROP_ABOVE);
    gr_arrange_drop(&P, sc, c, grp, GR_DROP_ABOVE);
    const GrObjId three[3] = { a, b, c };
    gr_arrange_align(&P, sc, three, 3, GR_ALIGN_LEFT, GR_TO_SELECTION, 0);
    GrRectF ra = gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL)), rb = gr_arrange_bounds(sc, gr_layer_get(sc, b, NULL)), rc = gr_arrange_bounds(sc, gr_layer_get(sc, c, NULL));
    CHECK(fabsf(ra.x - 100.0f) < 1e-3f && fabsf(rb.x - 100.0f) < 1e-3f && fabsf(rc.x - 100.0f) < 1e-3f, "left edges together, at the leftmost (one inside a group)");
    gr_arrange_align(&P, sc, three, 3, GR_ALIGN_HCENTER, GR_TO_CANVAS, 0);
    rb = gr_arrange_bounds(sc, gr_layer_get(sc, b, NULL));
    CHECK(fabsf(rb.x + rb.w * 0.5f - 960.0f) < 1e-3f, "centred on the canvas");
    gr_arrange_align(&P, sc, three, 3, GR_ALIGN_BOTTOM, GR_TO_KEY, c);
    ra = gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL)); rc = gr_arrange_bounds(sc, gr_layer_get(sc, c, NULL));
    CHECK(fabsf(rc.y - 600.0f) < 1e-3f && fabsf(ra.y + ra.h - 650.0f) < 1e-3f, "bottoms on the key layer's, which stays");
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(sc, a, NULL), gr_prop_find(GR_OBJ_LAYER, "x"), 0.0);
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(sc, c, NULL), gr_prop_find(GR_OBJ_LAYER, "x"), 1000.0);
    gr_arrange_align(&P, sc, three, 3, GR_SPACE_H, GR_TO_SELECTION, 0);
    ra = gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL)); rb = gr_arrange_bounds(sc, gr_layer_get(sc, b, NULL)); rc = gr_arrange_bounds(sc, gr_layer_get(sc, c, NULL));
    CHECK(fabsf((rb.x - (ra.x + ra.w)) - (rc.x - (rb.x + rb.w))) < 1e-3f && fabsf(ra.x) < 1e-3f && fabsf(rc.x - 1000.0f) < 1e-3f, "the same gap between each, the outermost staying");
    gr_arrange_align(&P, sc, three, 3, GR_DISTRIBUTE_H, GR_TO_CANVAS, 0);
    ra = gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL)); rc = gr_arrange_bounds(sc, gr_layer_get(sc, c, NULL));
    CHECK(fabsf(ra.x) < 1e-3f && fabsf(rc.x + rc.w - 1920.0f) < 1e-3f, "spread across the canvas, edge to edge");
    GrLayer* bl = gr_layer_get(sc, b, NULL);
    bl->locked = true;
    const float bx = bl->x;
    gr_arrange_align(&P, sc, three, 3, GR_ALIGN_RIGHT, GR_TO_CANVAS, 0);
    CHECK(gr_layer_get(sc, b, NULL)->x == bx, "a locked layer stays");
    bl = gr_layer_get(sc, b, NULL);
    bl->locked = false;
    /* one alone, against "the selection": its container */
    const float ax = gr_layer_get(sc, a, NULL)->x, bx1 = bl->x;
    gr_arrange_align(&P, sc, &a, 1, GR_ALIGN_HCENTER, GR_TO_SELECTION, a);
    ra = gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL));
    CHECK(fabsf(ra.x + ra.w * 0.5f - 960.0f) < 1e-3f, "one layer alone is centred on the canvas");
    gr_arrange_align(&P, sc, &a, 1, GR_ALIGN_LEFT, GR_TO_KEY, a);
    CHECK(fabsf(gr_arrange_bounds(sc, gr_layer_get(sc, a, NULL)).x) < 1e-3f, "the same when it is the key layer itself");
    gr_arrange_align(&P, sc, &b, 1, GR_ALIGN_RIGHT, GR_TO_SELECTION, b);
    rb = gr_arrange_bounds(sc, gr_layer_get(sc, b, NULL));
    const GrRectF rg = gr_arrange_bounds(sc, gr_layer_get(sc, grp, NULL));
    CHECK(fabsf(rb.x + rb.w - rg.x - rg.w) < 1e-3f, "one inside a group, at its group's edge");
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(sc, a, NULL), gr_prop_find(GR_OBJ_LAYER, "x"), ax);
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(sc, b, NULL), gr_prop_find(GR_OBJ_LAYER, "x"), bx1);
    /* moves and points through a turned group, and which group a pick lands on */
    g = gr_layer_get(sc, grp, NULL);
    gr_prop_set_num(&P, GR_OBJ_LAYER, g, gr_prop_find(GR_OBJ_LAYER, "rot"), 90.0);
    bl = gr_layer_get(sc, b, NULL);
    const GrRectF b0 = gr_arrange_bounds(sc, bl);
    float lx, ly;
    gr_arrange_delta(sc, bl, 30.0f, 0.0f, &lx, &ly);
    gr_prop_set_num(&P, GR_OBJ_LAYER, bl, gr_prop_find(GR_OBJ_LAYER, "x"), bl->x + lx);
    gr_prop_set_num(&P, GR_OBJ_LAYER, bl, gr_prop_find(GR_OBJ_LAYER, "y"), bl->y + ly);
    const GrRectF b1 = gr_arrange_bounds(sc, gr_layer_get(sc, b, NULL));
    CHECK(fabsf(b1.x - b0.x - 30.0f) < 1e-2f && fabsf(b1.y - b0.y) < 1e-2f, "a move on the canvas made in a turned group's own space");
    float gm[6], qx, qy;
    gr_arrange_matrix(sc, gr_layer_get(sc, grp, NULL), gm);
    gr_arrange_into(sc, grp, gm[0] * 40.0f + gm[2] * 25.0f + gm[4], gm[1] * 40.0f + gm[3] * 25.0f + gm[5], &qx, &qy);
    CHECK(fabsf(qx - 40.0f) < 1e-2f && fabsf(qy - 25.0f) < 1e-2f, "a canvas point taken into a turned group");
    CHECK(gr_arrange_top(sc, b) == grp && gr_arrange_top(sc, c) == c && gr_arrange_below(sc, b, grp) == b && gr_arrange_below(sc, b, 0) == grp && gr_arrange_below(sc, c, grp) == 0,
          "the outermost group of a layer, and the step under a group");
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(sc, grp, NULL), gr_prop_find(GR_OBJ_LAYER, "rot"), 0.0);
    GrLayer* cl = gr_layer_get(sc, c, NULL);
    const GrRectF cb = gr_arrange_bounds(sc, cl);
    gr_prop_set_num(&P, GR_OBJ_LAYER, cl, gr_prop_find(GR_OBJ_LAYER, "visible"), 0.0);
    gr_scene_plan(&P, scid, &L);
    CHECK(gr_arrange_pick(&L, cb.x + cb.w * 0.5f, cb.y + cb.h * 0.5f, 0.0f) != c, "a hidden layer can't be picked");
    /* an empty group in a scene where nothing is in a group (flattened without a tree) */
    GrScene* lone = gr_scene_add(&P, L"Lone", 1920, 1080, (GrRate){ 50, 1 });
    const GrObjId lone_id = lone->id;
    GrLayer* eg = gr_layer_add_kind(&P, lone, GR_LK_GROUP, 0, 10, 10, 100, 100);
    eg->repeat = 3;
    gr_layer_add_kind(&P, gr_scene_get(&P, lone_id), GR_LK_RECT, 0, 300, 300, 50, 50);
    const size_t nf = gr_scene_flatten(&P, lone_id, &L), np = gr_scene_plan(&P, lone_id, &L);
    CHECK(nf == 1 && np >= 2, "an empty group, even repeated, draws nothing and breaks nothing");
    gr_drawlist_free(&L);
    gr_prod_free(&P);
}
static void paint(void) {
    printf("Colours and paints:\n");
    float h = -1, s, v;
    gr_color_hsv(0xFFFF0000u, &h, &s, &v);
    CHECK(fabsf(h) < 1e-3f && fabsf(s - 1) < 1e-3f && fabsf(v - 1) < 1e-3f, "red is hue 0, full");
    bool round_trip = true;
    for (uint32_t c = 0; c < 0x1000000u && round_trip; c += 0x010307u) {
        float hh = 0, ss, vv;
        gr_color_hsv(0xFF000000u | c, &hh, &ss, &vv);
        round_trip = gr_color_of_hsv(hh, ss, vv, 0xFF) == (0xFF000000u | c);
    }
    CHECK(round_trip, "every colour through HSV and back, exactly");
    h = 123.0f;
    gr_color_hsv(0xFF808080u, &h, &s, &v);
    CHECK(h == 123.0f && s == 0.0f, "a grey keeps the hue it had");
    GrColor c = 0;
    CHECK(gr_color_parse(L"#8A69F8", &c) && c == 0xFF8A69F8u && gr_color_parse(L"80ff0000", &c) && c == 0x80FF0000u && gr_color_parse(L" #fff ", &c) && c == 0xFFFFFFFFu,
          "colours read as text: six, eight and three digits");
    CHECK(!gr_color_parse(L"#12345", &c) && !gr_color_parse(L"blue", &c) && !gr_color_parse(L"#123456789", &c), "nor anything else");
    wchar_t txt[16];
    gr_color_text(0xFF8A69F8u, txt, 16);
    bool ok = !wcscmp(txt, L"#8A69F8");
    gr_color_text(0x408A69F8u, txt, 16);
    CHECK(ok && !wcscmp(txt, L"#408A69F8"), "and written back");
    GrPaint p;
    memset(&p, 0, sizeof p);
    p.kind = GR_PAINT_SOLID;
    p.color = 0xFF204080u;
    gr_paint_kind(&p, GR_PAINT_LINEAR);
    CHECK(p.stops == 2 && p.stop[0].color == 0xFF204080u && p.stop[1].at == 1.0f && p.stop[1].color != p.stop[0].color && p.scale == 1.0f,
          "a solid colour made a gradient: from it to a lighter one");
    p.stop[0] = (GrStop){ 0.0f, 0xFF000000u };
    p.stop[1] = (GrStop){ 1.0f, 0xFFFFFFFFu };
    CHECK(gr_paint_at(&p, 0.5f) == 0xFF808080u && gr_paint_at(&p, -1.0f) == 0xFF000000u && gr_paint_at(&p, 2.0f) == 0xFFFFFFFFu, "the colour along it, held at the ends");
    p.stop[1].color = 0x00FF0000u;
    CHECK((gr_paint_at(&p, 0.5f) & 0xFFFFFFu) == 0x000000u && (gr_paint_at(&p, 0.5f) >> 24) == 0x80, "fading to clear mixes premultiplied: no red creeps in");
    p.stop[1].color = 0xFFFFFFFFu;
    int i = gr_paint_add_stop(&p, 0.25f);
    CHECK(i == 1 && p.stops == 3 && p.stop[1].at == 0.25f && p.stop[1].color == 0xFF404040u, "a stop added in between, as coloured as the gradient was there");
    i = gr_paint_move_stop(&p, 1, 0.9f);
    CHECK(i == 1 && p.stop[1].at == 0.9f, "moved, still in order");
    i = gr_paint_move_stop(&p, 0, 0.95f);
    CHECK(i == 1 && p.stop[0].at == 0.9f && p.stop[1].at == 0.95f && p.stop[1].color == 0xFF000000u, "moved past another: they swap places");
    CHECK(gr_paint_remove_stop(&p, 0) && p.stops == 2 && !gr_paint_remove_stop(&p, 0), "a stop taken away, never below two");
    for (int k = 0; k < 10; ++k) gr_paint_add_stop(&p, 0.1f * (float)k);
    CHECK(p.stops == GR_STOPS && gr_paint_add_stop(&p, 0.5f) == -1, "no more than eight");
    gr_paint_kind(&p, GR_PAINT_SOLID);
    CHECK(p.kind == GR_PAINT_SOLID && p.color == p.stop[0].color, "back to solid: the first stop's colour");
}

/* Points on a timeline, ids and classes, animating by doing, signals */
static void animation(void) {
    printf("Points, ids and classes, signals:\n");
    GrProduction P;
    gr_prod_init(&P);
    GrScene* sc = gr_scene_add(&P, L"Main", 1920, 1080, (GrRate){ 60, 1 });
    const GrObjId scid = sc->id;
    GrLayer* l = gr_layer_add_kind(&P, sc, GR_LK_RECT, 0, 10, 20, 100, 50);
    const GrObjId a = l->id;
    const GrObjId b = gr_layer_add_kind(&P, sc, GR_LK_RECT, 0, 300, 20, 100, 50)->id;
    const GrObjId c = gr_layer_add_kind(&P, sc, GR_LK_TEXT, 0, 500, 20, 100, 50)->id;
#define L(i) gr_layer_get(gr_scene_get(&P, scid), i, NULL)
    gr_prop_set(&P, GR_OBJ_LAYER, L(c), gr_prop_find(GR_OBJ_LAYER, "name"), L"Text");
    const GrProp* id = gr_prop_find(GR_OBJ_LAYER, "id"), *cls = gr_prop_find(GR_OBJ_LAYER, "class");
    CHECK(gr_prop_set(&P, GR_OBJ_LAYER, L(a), id, L"#id Screen 1") && !wcscmp(L(a)->tag, L"id-Screen-1"), "an id, tidied");
    CHECK(!gr_prop_set(&P, GR_OBJ_LAYER, L(b), id, L"ID-screen-1") && !L(b)->tag[0], "no two things with the same id");
    gr_prop_set(&P, GR_OBJ_LAYER, L(a), cls, L".logo, .sponsor logo");
    gr_prop_set(&P, GR_OBJ_LAYER, L(b), cls, L"sponsor");
    CHECK(!wcscmp(L(a)->classes, L"logo sponsor"), "classes, tidied, each once");
    GrTargets ts;
    gr_targets(&P, L".sponsor", 0, &ts);
    CHECK(ts.n == 2, "a class finds all that carry it");
    gr_targets_free(&ts);
    gr_targets(&P, L"#id-screen-1, .sponsor, Main/Text", 0, &ts);
    CHECK(ts.n == 3, "a list of them, each thing once");
    gr_targets_free(&ts);
    gr_targets(&P, L".spons", 0, &ts);
    CHECK(ts.n == 0, "a class is a whole word");
    gr_targets_free(&ts);
    GrTask* tk = gr_task_add(&P, L"Intro");
    const GrObjId t = tk->id;
    gr_task_step(tk, GR_ACT_HIDE, L".sponsor", NULL, NULL);
    gr_task_run(&P, t, NULL, 0, 0);
    CHECK(!L(a)->visible && !L(b)->visible && L(c)->visible, "one step acts on all of a class");
    gr_task_remove_step(&P, t, 0);
    int x = gr_track_of(&P, t, L".sponsor", "y", true);
    gr_key_put(&P, t, x, 1000, 220);
    gr_key_put(&P, t, x, 0, 20);
    gr_key_put(&P, t, x, 1500, 320);
    int col = gr_track_of(&P, t, L"Main/Text", "fill.color", true);
    gr_key_put(&P, t, col, 0, (double)0xFF000000u);
    gr_key_put(&P, t, col, 2000, (double)0xFFFF8040u);
    gr_key_set(&P, t, col, 0, -1, (double)0xFF000000u, GR_EASE_LINEAR);
    gr_key_set(&P, t, x, 0, -1, 20, GR_EASE_LINEAR);
    tk = gr_task_get(&P, t);
    CHECK(tk->tracks.items[x].keys.items[1].at_ms == 1000.0f && gr_task_length(tk) == 2000.0f, "points kept in order, the task as long as its last");
    gr_task_run(&P, t, NULL, 0, 0);
    CHECK(gr_task_running(&P, t, 0, NULL) && gr_prod_moving(&P), "running");
    gr_prod_tick(&P, 500000000);
    CHECK(fabsf(L(a)->y - 120) < 0.01f && fabsf(L(b)->y - 120) < 0.01f && L(c)->fill.color == 0xFF402010u, "half way between two points: numbers and colours");
    gr_prod_tick(&P, 1000000000);
    CHECK(L(a)->y == 220.0f, "exactly on a point at its moment");
    gr_prod_tick(&P, 1600000000);
    CHECK(L(a)->y == 320.0f, "the last one reached");
    L(a)->y = 7.0f;
    gr_prod_tick(&P, 1700000000);
    CHECK(L(a)->y == 7.0f, "past its last point a track lets go");
    gr_prod_tick(&P, 2100000000);
    CHECK(L(c)->fill.color == 0xFFFF8040u && !gr_prod_moving(&P), "over, everything where it ends");
    gr_prop_set_num(&P, GR_OBJ_TASK, gr_task_get(&P, t), gr_prop_find(GR_OBJ_TASK, "loop"), 1);
    gr_task_run(&P, t, NULL, 0, 0);
    gr_prod_tick(&P, 2100000000);
    gr_prod_tick(&P, 2500000000);
    CHECK(fabsf(L(a)->y - 120) < 0.01f && gr_prod_moving(&P), "going round: from the start again");
    gr_prop_set_num(&P, GR_OBJ_TASK, gr_task_get(&P, t), gr_prop_find(GR_OBJ_TASK, "loop"), 0);
    gr_task_stop(&P, t);
    CHECK(fabsf(gr_ease(GR_EASE_OVER, 1) - 1) < 1e-6f && gr_ease(GR_EASE_OVER, 0.7f) > 1.0f && fabsf(gr_ease(GR_EASE_BOUNCE, 1) - 1) < 1e-4f && fabsf(gr_ease(GR_EASE_OVER, 0)) < 1e-5f, "over and bounce start and end where they should");
    /* Renaming reaches the tasks */
    CHECK(gr_names_rename(&P, true, L"sponsor", L"ad"), "renamed");
    CHECK(!wcscmp(gr_task_get(&P, t)->tracks.items[x].target, L".ad") && gr_class_has(L(a)->classes, L"ad") && !gr_class_has(L(b)->classes, L"sponsor"), "a class renamed everywhere, tasks too");
    CHECK(gr_names_rename(&P, false, L"id-Screen-1", L"hero") && !wcscmp(L(a)->tag, L"hero"), "an id renamed");
    GrNameList nl = { 0 };
    gr_names_list(&P, &nl);
    CHECK(nl.count == 3 && !nl.items[0].cls && !wcscmp(nl.items[0].name, L"hero") && nl.items[1].uses == 2 && nl.items[1].steps == 1, "the list of them, with how many use each");
    gr_vec_free(&nl);
    /* Animating by doing */
    GrTask* tk2 = gr_task_add(&P, L"Second");
    const GrObjId t2 = tk2->id;
    L(a)->x = 10; L(b)->x = 300; L(a)->opacity = 1;
    GrAnimator an = { 0 };
    CHECK(gr_animate_start(&an, &P, t2, scid, 0), "animating");
    gr_animate_seek(&an, &P, 800);
    gr_prop_set_num(&P, GR_OBJ_LAYER, L(a), gr_prop_find(GR_OBJ_LAYER, "x"), 410);
    gr_prop_set_num(&P, GR_OBJ_LAYER, L(a), gr_prop_find(GR_OBJ_LAYER, "opacity"), 0.5);
    CHECK(gr_animate_tick(&an, &P, 1), "a change becomes points");
    tk2 = gr_task_get(&P, t2);
    CHECK(tk2->tracks.count == 2 && tk2->tracks.items[0].keys.count == 2 && tk2->tracks.items[0].keys.items[0].v == 10 && tk2->tracks.items[0].keys.items[1].at_ms == 800.0f && tk2->tracks.items[0].keys.items[1].v == 410, "where it was at the start, where it is at the cursor");
    CHECK(!wcscmp(tk2->tracks.items[0].target, L"#hero"), "called by its id");
    gr_animate_seek(&an, &P, 400);
    CHECK(fabsf(L(a)->x - 210) < 0.01f && gr_task_get(&P, t2)->tracks.items[0].keys.count == 2, "scrubbing poses the scene, and makes no points");
    gr_animate_play(&an, &P, 1000);
    gr_animate_tick(&an, &P, 1000 + 200000000);
    CHECK(L(a)->x > 210.0f && an.playing, "playing from the cursor");
    gr_animate_tick(&an, &P, 1000 + 900000000);
    CHECK(L(a)->x == 410.0f && !an.playing && gr_task_get(&P, t2)->tracks.items[0].keys.count == 2, "to its end");
    gr_proc_add(&P, L(a), GR_PROC_BLUR);
    gr_animate_tick(&an, &P, 1);
    CHECK(gr_task_get(&P, t2)->tracks.count == 2, "an effect put on is no animation of it");
    gr_animate_stop(&an, &P);
    CHECK(L(a)->x == 10.0f && L(a)->opacity == 1.0f && L(a)->proc[0].kind == GR_PROC_BLUR, "off: the layers as they were, what else was done kept");
    /* In preparation: the draft is posed, the live scene untouched */
    GrScene* d = gr_scene_draft(&P, scid, true);
    const GrObjId did = d->id;
    CHECK(!wcscmp(d->layers.items[0].tag, L"hero"), "a draft's layer keeps the id");
    gr_animate_start(&an, &P, t2, did, 800);
    CHECK(gr_scene_get(&P, did)->layers.items[0].x == 410.0f && L(a)->x == 10.0f, "preparing: only the draft moves");
    gr_animate_stop(&an, &P);
    /* Signals */
    const GrSignal s1 = { GR_SIG_KEY, VK_F5, GR_MOD_CTRL, 0, L"Ctrl+F5" }, s2 = { GR_SIG_KEY, VK_F5, 0, 0, L"F5" };
    gr_vec_push(&gr_task_get(&P, t2)->signals, s1);
    CHECK(gr_prod_signal(&P, &s2, 0) == 0 && gr_prod_signal(&P, &s1, 0) == 1 && gr_task_running(&P, t2, 1, NULL), "a key runs its task, another doesn't");
    gr_task_stop(&P, t2);
    const GrObjId other = gr_scene_add(&P, L"Other", 1920, 1080, (GrRate){ 60, 1 })->id;
    GrBank* bk = gr_bank_add(&P, L"Program");
    bk->program = scid;
    gr_prod_tick(&P, 1);
    const GrSignal air = { GR_SIG_AIR, other, 0, 0, L"Other" };
    gr_vec_push(&gr_task_get(&P, t2)->signals, air);
    CHECK(!gr_prod_moving(&P), "nothing yet");
    gr_bank_program(&P, gr_bank_get(&P, bk->id), other);
    gr_prod_tick(&P, 2);
    CHECK(gr_task_running(&P, t2, 3, NULL), "a scene coming on air is a signal");
    gr_task_stop(&P, t2);
    /* Saved and read back */
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"gr_animtest.greedy");
    size_t n1, n2;
    char* t1 = gr_prod_text(&P, &n1);
    gr_prod_save(&P, path);
    GrProduction Q;
    gr_prod_init(&Q);
    CHECK(gr_prod_load(&Q, path), "read back");
    char* tt = gr_prod_text(&Q, &n2);
    CHECK(t1 && tt && n1 == n2 && !memcmp(t1, tt, n1), "byte for byte: tracks, points, signals, ids and classes");
    CHECK(gr_task_get(&Q, t) && gr_task_get(&Q, t)->tracks.count == 2 && gr_task_get(&Q, t2)->signals.count == 2 && gr_task_get(&Q, t)->tracks.items[x].keys.items[0].ease == GR_EASE_LINEAR, "with their points, curves and signals");
    free(t1); free(tt);
    DeleteFileW(path);
    gr_prod_free(&Q);
    /* A file that can't be read is never saved over */
    {
        wchar_t dir[MAX_PATH], file[MAX_PATH], save[MAX_PATH], kept[MAX_PATH];
        GetTempPathW(MAX_PATH, dir);
        wcscat(dir, L"gr_opentest");
        CreateDirectoryW(dir, NULL);
        swprintf(file, MAX_PATH, L"%ls\\a.b.greedy", dir);
        gr_prod_init(&Q);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_NONE && !wcscmp(save, file), "no file: a new production");
        gr_prod_save(&P, file);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_OK && !wcscmp(save, file) && !kept[0], "a good one: nothing kept aside");
        size_t len;
        char* good = gr_prod_text(&P, &len);
        FILE* f = _wfopen(file, L"wb"); fwrite(good, 1, len / 2, f); fclose(f);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_CUT && Q.scenes.count && GetFileAttributesW(kept) != INVALID_FILE_ATTRIBUTES, "cut short: what there is, and the file kept");
        DeleteFileW(kept);
        f = _wfopen(file, L"wb"); fwrite(good, 1, len, f); fclose(f);
        f = _wfopen(file, L"r+b"); fseek(f, (long)(len / 2), SEEK_SET); for (size_t i = len / 2; i < len; ++i) fputc(0, f); fclose(f);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_CUT, "its second half all noughts");
        DeleteFileW(kept);
        f = _wfopen(file, L"wb"); fputs("not it", f); fclose(f);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_BAD && !Q.scenes.count && !wcscmp(save, file), "not a production: empty");
        char back[16] = "";
        f = _wfopen(kept, L"rb"); if (f) { fread(back, 1, 15, f); fclose(f); }
        CHECK(!strcmp(back, "not it"), "the file kept byte for byte");
        DeleteFileW(kept);
        f = _wfopen(file, L"wb"); fclose(f);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_BAD, "an empty file too");
        DeleteFileW(kept);
        f = _wfopen(file, L"wb"); fwrite(good, 1, len, f); fclose(f);
        HANDLE lock = CreateFileW(file, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_AWAY && wcscmp(save, file) && wcsstr(save, L"a.b.new-") && !kept[0], "held by another program: left alone, saved elsewhere");
        CloseHandle(lock);
        CHECK(gr_prod_open(&Q, file, save, kept) == GR_OPENED_OK, "and there the next time");
        free(good);
        gr_prod_free(&Q);
        DeleteFileW(file);
        RemoveDirectoryW(dir);
    }
    /* How much it costs: 200 tracks on 50 layers of 1 000, found by id */
    {
        GrProduction B;
        gr_prod_init(&B);
        for (int i = 0; i < 10; ++i) {
            wchar_t nm[32];
            swprintf(nm, 32, L"S%d", i);
            const GrObjId bs = gr_scene_add(&B, nm, 1920, 1080, (GrRate){ 60, 1 })->id;
            for (int k = 0; k < 100; ++k) {
                GrLayer* bl = gr_layer_add_kind(&B, gr_scene_get(&B, bs), GR_LK_RECT, 0, 0, 0, 10, 10);
                wchar_t tg[32];
                swprintf(tg, 32, L"id-%d-%d", i, k);
                if (k % 2) gr_prop_set(&B, GR_OBJ_LAYER, bl, id, tg); else gr_prop_set(&B, GR_OBJ_LAYER, bl, gr_prop_find(GR_OBJ_LAYER, "name"), tg);
            }
        }
        const GrObjId bt = gr_task_add(&B, L"Big")->id;
        static const char* const pr[4] = { "x", "y", "opacity", "rot" };
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < 50; ++i) for (int q = 0; q < 4; ++q) {
                wchar_t tg[32];
                swprintf(tg, 32, pass ? L"S9/id-9-%d" : L"#id-9-%d", i % 50 * 2 + (pass ? 0 : 1));
                const int tr = gr_track_of(&B, bt, tg, pr[q], true);
                gr_key_put(&B, bt, tr, 0, 0);
                gr_key_put(&B, bt, tr, 10000, 1);
            }
            gr_task_run(&B, bt, NULL, 0, 0);
            const int64_t b0 = gr_clock_ticks();
            for (int i = 1; i <= 100; ++i) gr_prod_tick(&B, (GrTime)i * 16000000);
            const double ms = gr_clock_ticks_ms(gr_clock_ticks() - b0) / 100.0;
            printf("  %d tracks on layers of 1 000, by %s: %.3f ms a tick\n", pass ? 400 : 200, pass ? "id and name" : "id", ms);
            CHECK(ms < 1.0, "tracks cost little");
            gr_task_stop(&B, bt);
        }
        gr_prod_free(&B);
    }
    /* A copy of a layer is another thing */
    const GrLayer* dup = gr_layer_duplicate(&P, gr_scene_get(&P, scid), a);
    CHECK(dup && !dup->tag[0] && gr_class_has(dup->classes, L"ad"), "a copy keeps the classes, not the id");
#undef L
    gr_prod_free(&P);
}

/* Scenes, layers and tasks copied, moved, renamed and deleted; and every change taken back */
static void editing(void) {
    printf("Editing (copies, the clipboard, names, undo):\n");
    GrProduction P;
    gr_prod_init(&P);
    const GrObjId bank = gr_bank_add(&P, L"Main")->id;
    const GrObjId cam = device(&P, L"Cam", 1920, 1080, 50, 0)->id;
    const GrObjId a = gr_scene_add(&P, L"Scene 1", 1920, 1080, (GrRate){ 60, 1 })->id;
    const GrObjId b = gr_scene_add(&P, L"Scene 2", 1920, 1080, (GrRate){ 60, 1 })->id;
#define SC(i) gr_scene_get(&P, i)
    const GrObjId lcam = gr_layer_add(&P, SC(a), cam)->id;
    const GrObjId grp = gr_layer_add_kind(&P, SC(a), GR_LK_GROUP, 0, 100, 50, 400, 300)->id;
    const GrObjId in = gr_layer_add_kind(&P, SC(a), GR_LK_RECT, grp, 10, 20, 30, 30)->id;
    /* Scenes */
    const GrObjId c1 = gr_scene_dup(&P, a)->id, c2 = gr_scene_dup(&P, a)->id, c3 = gr_scene_dup(&P, c1)->id;
    CHECK(!wcscmp(SC(c1)->name, L"Scene 1 copy") && !wcscmp(SC(c2)->name, L"Scene 1 copy 2") && !wcscmp(SC(c3)->name, L"Scene 1 copy 3"), "copies have names of their own");
    CHECK(P.scenes.items[1].id == c2 && P.scenes.items[2].id == c1 && P.scenes.items[3].id == c3 && P.scenes.items[4].id == b, "a copy goes right after its original");
    CHECK(SC(c1)->layers.count == 3 && SC(c1)->layers.items[2].parent == SC(c1)->layers.items[1].id, "with all it holds, groups pointing at their copies");
    gr_scene_place(&P, c3, a);
    CHECK(P.scenes.items[0].id == c3 && gr_scene_get(&P, a)->id == a && gr_scene_find(&P, L"Scene 2")->id == b, "moved in the list, all still found");
    gr_scene_place(&P, c3, 0);
    CHECK(P.scenes.items[P.scenes.count - 1].id == c3, "and to the end");
    /* Layers: a copy, and the clipboard to another scene */
    const GrObjId d1 = gr_layer_duplicate(&P, SC(a), in)->id, d2 = gr_layer_duplicate(&P, SC(a), in)->id;
    CHECK(wcscmp(gr_layer_get(SC(a), d1, NULL)->name, gr_layer_get(SC(a), d2, NULL)->name), "two copies of a layer, two names");
    gr_layer_remove(&P, SC(a), d1);
    gr_layer_remove(&P, SC(a), d2);
    GrLayerClip clip = { 0 };
    GrObjId roots[8];
    CHECK(gr_layers_copy(SC(a), (GrObjId[]){ grp, in }, 2, &clip) == 2 && clip.scene == a, "a group copied takes what it holds, once");
    CHECK(gr_layers_paste(&P, SC(b), &clip, 0, roots, 8) == 1 && SC(b)->layers.count == 2, "pasted into another scene");
    CHECK(SC(b)->layers.items[1].parent == roots[0] && SC(b)->layers.items[0].x == 100.0f, "in the same place, its content inside it");
    CHECK(gr_layers_paste(&P, SC(a), &clip, grp, roots, 8) == 1 && gr_layer_get(SC(a), roots[0], NULL)->x == 120.0f, "pasted where it came from it stands aside");
    CHECK(wcscmp(gr_layer_get(SC(a), roots[0], NULL)->name, gr_layer_get(SC(a), grp, NULL)->name), "with another name");
    size_t i0, i1;
    gr_layer_get(SC(a), grp, &i0); gr_layer_get(SC(a), roots[0], &i1);
    CHECK(i1 == i0 + 1, "just above the one selected");
    CHECK(gr_layers_copy(SC(a), &in, 1, &clip) == 1 && gr_layers_paste(&P, SC(b), &clip, 0, roots, 8) == 1 &&
          gr_layer_get(SC(b), roots[0], NULL)->x == 110.0f && gr_layer_get(SC(b), roots[0], NULL)->y == 70.0f, "one out of its group stands where it was seen");
    GrSource* nest = gr_src_add(&P, GR_SRC_SCENE, L"Scene 1 inside");
    nest->scene = a;
    const GrObjId nid = nest->id, nl = gr_layer_add(&P, SC(b), nid)->id;
    gr_layers_copy(SC(b), &nl, 1, &clip);
    CHECK(gr_layers_paste(&P, SC(a), &clip, 0, roots, 8) == 0 && P.error[0], "a scene is never pasted inside itself");
    gr_layerclip_free(&clip);
    /* Tasks: made for a scene, copied, and what they name renamed */
    const GrObjId t = gr_task_add(&P, L"Fly")->id;
#define TK(i) gr_task_get(&P, i)
    TK(t)->scene = a;
    gr_task_step(TK(t), GR_ACT_PROGRAM, L"Scene 1", "", L"");
    gr_task_step(TK(t), GR_ACT_SHOW, L"Cam", "", L"");
    gr_key_put(&P, t, gr_track_of(&P, t, L"Scene 1/Cam", "x", true), 100, 5);
    GrSignal sig = { GR_SIG_AIR, b, 0, 0, L"Scene 2" };
    gr_vec_push(&TK(t)->signals, sig);
    const GrObjId t2 = gr_task_dup(&P, t)->id;
    CHECK(!wcscmp(TK(t2)->name, L"Fly copy") && TK(t2)->tracks.items[0].keys.count == 1 && TK(t2)->steps.count == 2 && !TK(t2)->signals.count && TK(t2)->scene == a, "a task copied, what sets it off not");
    CHECK(TK(t2)->tracks.items[0].keys.items != TK(t)->tracks.items[0].keys.items, "with points of its own");
    gr_prop_set(&P, GR_OBJ_SCENE, SC(a), gr_prop_find(GR_OBJ_SCENE, "name"), L"Opening");
    CHECK(!wcscmp(TK(t)->steps.items[0].target, L"Opening") && !wcscmp(TK(t)->tracks.items[0].target, L"Opening/Cam"), "a scene renamed: its tasks follow");
    gr_prop_set(&P, GR_OBJ_LAYER, gr_layer_get(SC(a), lcam, NULL), gr_prop_find(GR_OBJ_LAYER, "name"), L"Wide");
    CHECK(!wcscmp(TK(t)->tracks.items[0].target, L"Opening/Wide") && !wcscmp(TK(t)->steps.items[1].target, L"Opening/Wide"), "a layer renamed too");
    GrScene* dr = gr_scene_draft(&P, a, true);
    const GrObjId drid = dr->id;
    gr_prop_set(&P, GR_OBJ_LAYER, &dr->layers.items[0], gr_prop_find(GR_OBJ_LAYER, "name"), L"Close");
    CHECK(!wcscmp(TK(t)->tracks.items[0].target, L"Opening/Wide"), "in a preparation, not yet");
    gr_scene_send(&P, a);
    CHECK(!wcscmp(TK(t)->tracks.items[0].target, L"Opening/Close"), "but when it is sent");
    gr_prop_set(&P, GR_OBJ_SCENE, SC(drid), gr_prop_find(GR_OBJ_SCENE, "name"), L"Start");
    CHECK(!wcscmp(SC(a)->name, L"Start") && !wcscmp(SC(drid)->name, L"Start") && !wcscmp(TK(t)->tracks.items[0].target, L"Start/Close"), "a preparation is called what its scene is");
    gr_task_rescene(&P, t, c1);
    CHECK(TK(t)->scene == c1 && !wcscmp(TK(t)->tracks.items[0].target, L"Scene 1 copy/Close") && !wcscmp(TK(t)->steps.items[0].target, L"Start"), "made for another scene: its layers are that one's, what it switches stays");
    gr_task_place(&P, t2, t);
    CHECK(P.tasks.items[0].id == t2 && gr_task_get(&P, t)->id == t, "tasks moved in the list");
    /* Undo */
    GrBank* bk = gr_bank_get(&P, bank);
    gr_bank_program(&P, bk, a);
    GrUndo u = { 0 };
    gr_undo_reset(&u, &P);
    CHECK(!gr_undo_back(&u, &P) && !gr_undo_note(&u, &P), "nothing to undo yet");
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(SC(a), lcam, NULL), gr_prop_find(GR_OBJ_LAYER, "x"), 77.0);
    CHECK(gr_undo_note(&u, &P), "a change is a step");
    gr_scene_remove(&P, b);
    CHECK(!gr_scene_get(&P, b) && !TK(t)->signals.count, "a scene deleted, and what it set off with it");
    gr_bank_program(&P, gr_bank_get(&P, bank), c2);
    CHECK(gr_undo_back(&u, &P) && gr_scene_get(&P, b) && SC(b)->layers.count == 4 && TK(t)->signals.count == 1, "deleting it undone: all of it is back");
    CHECK(gr_bank_get(&P, bank)->program == c2, "what is on air is never switched by it");
    CHECK(gr_src_get(&P, cam)->res == 1 && gr_src_get(&P, cam)->w == 1920, "nor what the devices say");
    CHECK(gr_undo_back(&u, &P) && gr_layer_get(SC(a), lcam, NULL)->x == 0.0f && !gr_undo_back(&u, &P), "and the one before, to the first");
    CHECK(gr_undo_forward(&u, &P) && gr_undo_forward(&u, &P) && !gr_scene_get(&P, b) && gr_layer_get(SC(a), lcam, NULL)->x == 77.0f && !gr_undo_forward(&u, &P), "made again, both");
    const GrObjId fresh = gr_scene_add(&P, L"New", 100, 100, (GrRate){ 60, 1 })->id;
    gr_undo_note(&u, &P);
    gr_bank_program(&P, gr_bank_get(&P, bank), fresh);
    CHECK(!gr_undo_back(&u, &P) && gr_scene_get(&P, fresh) && P.error[0], "what would take the scene on air away is refused");
    gr_bank_program(&P, gr_bank_get(&P, bank), a);
    CHECK(gr_undo_back(&u, &P) && !gr_scene_get(&P, fresh), "off air, it goes");
    const GrObjId n2 = gr_scene_add(&P, L"Other", 100, 100, (GrRate){ 60, 1 })->id;
    CHECK(n2 != fresh && !gr_undo_forward(&u, &P), "a new change: nothing to make again, and ids are never used twice");
    gr_task_run(&P, t2, NULL, 0, 0);
    GrRun run; memset(&run, 0, sizeof run); run.task = t2; run.wake = MS(1e6);
    gr_vec_push(&P.runs, run);
    gr_undo_back(&u, &P);
    CHECK(P.runs.count >= 1, "a task running goes on");
    /* a preparation left untouched is no step, and goes on over an undo */
    gr_prod_free(&P);
    gr_prod_init(&P);
    const GrObjId s = gr_scene_add(&P, L"S", 100, 100, (GrRate){ 60, 1 })->id;
    const GrObjId r = gr_layer_add_kind(&P, SC(s), GR_LK_RECT, 0, 0, 0, 10, 10)->id;
    gr_undo_reset(&u, &P);
    const GrObjId sd = gr_scene_draft(&P, s, true)->id;
    CHECK(!gr_undo_note(&u, &P), "opening a preparation is no change");
    gr_prop_set_num(&P, GR_OBJ_LAYER, gr_layer_get(SC(s), r, NULL), gr_prop_find(GR_OBJ_LAYER, "x"), 5.0);
    gr_undo_back(&u, &P);
    CHECK(gr_scene_get(&P, sd) && SC(sd)->draft_of == s && gr_layer_get(SC(s), r, NULL)->x == 0.0f, "it goes on, by the same id");
    /* posed while it is animated: what is kept is what it is */
    const GrObjId at = gr_task_add(&P, L"A")->id;
    gr_key_put(&P, at, gr_track_of(&P, at, L"S/Rectangle 1", "x", true), 0, 50);
    GrAnimator an = { 0 };
    gr_animate_start(&an, &P, at, s, 0);
    CHECK(gr_layer_get(SC(s), r, NULL)->x == 50.0f, "posed");
    const uint32_t ver = P.version;
    gr_animate_lift(&an, &P);
    CHECK(gr_layer_get(SC(s), r, NULL)->x == 0.0f, "lifted: as it is");
    gr_animate_lift(&an, &P);
    CHECK(gr_layer_get(SC(s), r, NULL)->x == 50.0f && P.version == ver, "and posed again, unnoticed");
    gr_animate_stop(&an, &P);
    CHECK(gr_layer_get(SC(s), r, NULL)->x == 0.0f, "ends as it was");
    gr_undo_free(&u);
#undef SC
#undef TK
    gr_prod_free(&P);
}

int main(void) {    gr_clock_init();
    expressions();
    design();
    preparation();
    arrange();
    paint();
    animation();
    hdr_math();
    timelines();
    layouts();
    editing();
    taskedits();
    studio();
    grading();
    grade_editing();
    color_scopes();
    scale();
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
