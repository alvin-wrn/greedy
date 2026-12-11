#include "media/gr_previewof.h"
#include "media/gr_mtree.h"
#include <string.h>
#include <wchar.h>

bool gr_preview_of_res(GrResId id, GrPreviewSource* s) {
    GrResInfo it;
    if (!gr_res_get(id, &it)) return false;
    memset(s, 0, sizeof *s);
    switch (it.kind) {
        case GR_RES_DISPLAY:  s->kind = GR_PREVIEW_SCREEN; break;
        case GR_RES_WINDOW:   s->kind = GR_PREVIEW_WINDOW; break;
        case GR_RES_CAMERA:   s->kind = GR_PREVIEW_CAMERA; wcsncpy(s->path, it.key, MAX_PATH - 1); break;
        case GR_RES_ASIO_BUS: s->kind = GR_PREVIEW_BUS; break;
        case GR_RES_AUDIO_IN:
        case GR_RES_AUDIO_OUT:
        case GR_RES_AUDIO_LOOPBACK:
        case GR_RES_APP_LOOPBACK:
            s->kind = GR_PREVIEW_AUDIO;
            wcsncpy(s->path, it.key, MAX_PATH - 1);
            break;
        default:              s->kind = GR_PREVIEW_OTHER; break;
    }
    s->res = it.id;
    s->ext = s->kind == GR_PREVIEW_AUDIO ? (uint64_t)it.kind | (it.kind == GR_RES_APP_LOOPBACK ? it.ext << 32 : 0) : it.ext;
    wcsncpy(s->name, it.name, 127);
    wcsncpy(s->detail, it.detail, 127);
    return true;
}

bool gr_preview_of_file(const wchar_t* path, GrPreviewSource* s) {
    if (!path || !path[0]) return false;
    memset(s, 0, sizeof *s);
    const GrMtType t = gr_mt_file_type(path);
    s->kind = t == GR_MT_IMAGE ? GR_PREVIEW_IMAGE : t == GR_MT_VIDEO ? GR_PREVIEW_VIDEO : t == GR_MT_AUDIO ? GR_PREVIEW_SOUND : GR_PREVIEW_OTHER;
    wcsncpy(s->path, path, MAX_PATH - 1);
    const wchar_t* slash = wcsrchr(s->path, L'\\');
    wcsncpy(s->name, slash ? slash + 1 : s->path, 127);
    if (slash) wcsncpy(s->detail, s->path, (size_t)GR_MIN(127, (int)(slash - s->path)));
    return true;
}