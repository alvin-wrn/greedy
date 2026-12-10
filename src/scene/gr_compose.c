#include "scene/gr_compose.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

const wchar_t* const gr_title_labels[GR_TITLE_KINDS] = { L"Lower third", L"Full-screen graphic", L"Ticker", L"Score", L"Clock", L"Bug" };

GrObjId gr_compose_source(GrProduction* P, GrResId res, const wchar_t* path) {
    if (res) {
        GrResInfo r;
        if (!gr_res_get(res, &r)) return 0;
        for (size_t i = 0; i < P->sources.count; ++i)
            if (P->sources.items[i].kind == GR_SRC_DEVICE && P->sources.items[i].res_kind == (int)r.kind && !wcscmp(P->sources.items[i].key, r.key)) return P->sources.items[i].id;
        GrSource* s = gr_src_add(P, GR_SRC_DEVICE, r.name);
        if (!s) return 0;
        s->res_kind = (int)r.kind;
        wcsncpy(s->key, r.key, GR_COUNT(s->key) - 1);
        int w = 0, h = 0;
        if (swscanf(r.detail, L"%d \x00D7 %d", &w, &h) == 2) { s->w = w; s->h = h; }
        if (r.kind <= GR_RES_ASIO_BUS) { s->channels = r.kind == GR_RES_AUDIO_OUT ? r.out_ch : r.in_ch ? r.in_ch : r.out_ch; s->rate = r.rate; }
        const GrObjId id = s->id;
        gr_prod_resolve(P);
        return id;
    }
    if (!path || !path[0]) return 0;
    for (size_t i = 0; i < P->sources.count; ++i)
        if (P->sources.items[i].kind == GR_SRC_FILE && !_wcsicmp(P->sources.items[i].path, path)) return P->sources.items[i].id;
    const wchar_t* name = wcsrchr(path, L'\\');
    GrSource* s = gr_src_add(P, GR_SRC_FILE, name ? name + 1 : path);
    if (!s) return 0;
    wcsncpy(s->path, path, MAX_PATH - 1);
    const wchar_t* ext = wcsrchr(path, L'.');
    static const wchar_t* const kSound[] = { L".wav", L".mp3", L".flac", L".aac", L".m4a", L".wma", L".ogg", L".aiff", L".aif" };
    for (size_t k = 0; ext && k < GR_COUNT(kSound); ++k) if (!_wcsicmp(ext, kSound[k])) { s->channels = 2; s->rate = 48000; }
    const GrObjId id = s->id;
    gr_prod_resolve(P);
    return id;
}

GrObjId gr_compose_add(GrProduction* P, GrObjId scene, GrObjId source) {
    GrScene* sc = gr_scene_get(P, scene);
    if (!sc || !gr_src_get(P, source)) { swprintf(P->error, 160, L"Nothing to add"); return 0; }
    GrLayer* l = gr_layer_add(P, sc, source);
    return l ? l->id : 0;
}

GrObjId gr_compose_add_made(GrProduction* P, GrObjId scene, GrSrcKind kind, GrTitleKind title) {
    if (!gr_scene_get(P, scene)) return 0;
    wchar_t name[64];
    const wchar_t* base = kind == GR_SRC_TITLE ? gr_title_labels[title < GR_TITLE_KINDS ? title : 0] : L"Matte";
    for (int n = 1;; ++n) { swprintf(name, 64, L"%ls %d", base, n); if (!gr_src_find(P, name)) break; }
    GrSource* s = gr_src_add(P, kind, name);
    if (!s) return 0;
    if (kind == GR_SRC_TITLE) {
        s->title = title;
        s->color = 0xFF8A69F8u;
        /* Texts to start from, the ones each kind of graphic is read by */
        switch (title) {
            case GR_TITLE_LOWER_THIRD: gr_src_field(P, s, "name", L"Name Surname"); gr_src_field(P, s, "title", L"Role or place"); break;
            case GR_TITLE_FULL:        gr_src_field(P, s, "title", L"Headline"); gr_src_field(P, s, "text", L"A line of detail"); break;
            case GR_TITLE_TICKER:      gr_src_field(P, s, "text", L"Latest: the text that scrolls along the bottom"); break;
            case GR_TITLE_SCORE:       gr_src_field(P, s, "home", L"HOME"); gr_src_field(P, s, "away", L"AWAY"); gr_src_field(P, s, "home_score", L"0"); gr_src_field(P, s, "away_score", L"0"); gr_src_field(P, s, "minute", L"0'"); break;
            case GR_TITLE_CLOCK:       gr_src_field(P, s, "format", L"HH:mm:ss"); break;
            case GR_TITLE_BUG:         gr_src_field(P, s, "text", L"LIVE"); break;
            default: break;
        }
    } else {
        s->color = 0xFF202028u;
    }
    return gr_compose_add(P, scene, s->id);
}

GrObjId gr_compose_nest(GrProduction* P, GrObjId scene, GrObjId inner, float cx, float cy) {
    const GrScene* in = gr_scene_get(P, inner);
    if (!in || inner == scene || !gr_scene_get(P, scene)) return 0;
    GrSource* s = NULL;
    for (size_t i = 0; i < P->sources.count && !s; ++i) if (P->sources.items[i].kind == GR_SRC_SCENE && P->sources.items[i].scene == inner) s = &P->sources.items[i];
    if (!s) { wchar_t nm[64]; wcsncpy(nm, in->name, 63); nm[63] = 0; s = gr_src_add(P, GR_SRC_SCENE, nm); if (!s) return 0; s->scene = inner; }
    const GrObjId sid = s->id;
    GrScene* sc = gr_scene_get(P, scene);
    GrLayer* l = gr_layer_add(P, sc, sid);
    if (!l) return 0;                                       /* a loop: error says why */
    if (cx < 0.0f) { cx = sc->w * 0.5f; cy = sc->h * 0.5f; }
    const float w = roundf(l->w * 0.5f), h = roundf(l->h * 0.5f);
    const GrObjId lid = l->id;
    const GrProp* px = gr_prop_find(GR_OBJ_LAYER, "x"), *py = gr_prop_find(GR_OBJ_LAYER, "y"), *pw = gr_prop_find(GR_OBJ_LAYER, "w"), *ph = gr_prop_find(GR_OBJ_LAYER, "h");
    gr_prop_set_num(P, GR_OBJ_LAYER, l, pw, w);
    gr_prop_set_num(P, GR_OBJ_LAYER, l, ph, h);
    gr_prop_set_num(P, GR_OBJ_LAYER, l, px, roundf(GR_CLAMP(cx - w * 0.5f, 0.0f, sc->w - w)));
    gr_prop_set_num(P, GR_OBJ_LAYER, l, py, roundf(GR_CLAMP(cy - h * 0.5f, 0.0f, sc->h - h)));
    return lid;
}
