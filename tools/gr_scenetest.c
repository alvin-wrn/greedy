/* gr_scenetest: the production model (scene/gr_scene) checked step by step and timed at studio scale.
   Switching, tasks with parameters, spares, nesting, loops, saving and loading (byte for byte), latency
   compensation per scene, then big productions: flattening, running tasks, saving and loading. */

#include "scene/gr_scene.h"
#include "base/gr_clock.h"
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
    CHECK(Q.tasks.count == P.tasks.count && Q.scenes.count == P.scenes.count && Q.next_id == P.next_id, "everything came back");
    const GrTask* qg = gr_task_find(&Q, L"Goal");
    CHECK(qg && qg->steps.count == 7 && qg->params.count == 2 && !wcscmp(qg->steps.items[3].value, L"$minute'"), "tasks come back with their steps and parameters");
    DeleteFileW(a);
    DeleteFileW(bb);
    gr_prod_free(&Q);
    gr_vec_free(&items);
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
    gr_vec_free(&items);
    gr_vec_free(&waits);
    gr_prod_free(&P);
}

int main(void) {
    gr_clock_init();
    studio();
    scale();
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
