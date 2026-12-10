#include "ui/gr_filepick.h"
#include <windows.h>
#include <shobjidl.h>

bool gr_pick_media_file(wchar_t* out, int cap) {
    IFileOpenDialog* d = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void**)&d)) || !d) return false;
    static const COMDLG_FILTERSPEC kTypes[] = {
        { L"Media", L"*.mp4;*.mov;*.mkv;*.avi;*.wmv;*.m4v;*.webm;*.mxf;*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.heic;*.jxr;*.wdp;*.wav;*.mp3;*.flac;*.aac;*.m4a;*.wma;*.ogg;*.aif;*.aiff" },
        { L"Video", L"*.mp4;*.mov;*.mkv;*.avi;*.wmv;*.m4v;*.webm;*.mxf" },
        { L"Pictures", L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.heic;*.jxr;*.wdp" },
        { L"Sound", L"*.wav;*.mp3;*.flac;*.aac;*.m4a;*.wma;*.ogg;*.aif;*.aiff" },
        { L"All files", L"*.*" },
    };
    IFileOpenDialog_SetFileTypes(d, 5, kTypes);
    IFileOpenDialog_SetTitle(d, L"Add a file to the scene");
    bool ok = false;
    if (SUCCEEDED(IFileOpenDialog_Show(d, GetActiveWindow()))) {
        IShellItem* it = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(d, &it)) && it) {
            wchar_t* path = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &path)) && path) {
                wcsncpy(out, path, (size_t)cap - 1);
                out[cap - 1] = 0;
                ok = true;
                CoTaskMemFree(path);
            }
            IShellItem_Release(it);
        }
    }
    IFileOpenDialog_Release(d);
    return ok;
}
