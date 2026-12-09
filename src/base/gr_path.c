#include "base/gr_path.h"
#include <windows.h>
#include <wchar.h>

const wchar_t* gr_exe_dir(void) {
    static wchar_t dir[MAX_PATH];
    if (!dir[0]) {
        DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) { dir[0] = L'.'; dir[1] = L'\\'; dir[2] = 0; return dir; }
        wchar_t* s = wcsrchr(dir, L'\\');
        if (s) s[1] = 0;
    }
    return dir;
}
