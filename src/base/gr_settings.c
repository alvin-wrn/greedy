#include "base/gr_settings.h"
#include "base/gr_incident.h"
#include "base/gr_vec.h"
#include "base/gr_writer.h"
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct Kv { char key[64]; wchar_t* val; } Kv;

static GR_VEC(Kv) g_kv;
static wchar_t    g_path[MAX_PATH * 2];
static wchar_t    g_name[64];
static bool       g_dirty;

static Kv* find(const char* key) {
    for (size_t i = 0; i < g_kv.count; ++i) if (!strcmp(g_kv.items[i].key, key)) return &g_kv.items[i];
    return NULL;
}

static void put_raw(const char* key, const wchar_t* v) {
    Kv* k = find(key);
    if (k && !wcscmp(k->val, v)) return;
    wchar_t* copy = _wcsdup(v);
    if (!copy) return;
    if (k) { free(k->val); k->val = copy; }
    else {
        Kv n;
        memset(&n, 0, sizeof n);
        strncpy(n.key, key, sizeof n.key - 1u);
        n.val = copy;
        if (!gr_vec_push(&g_kv, n)) { free(copy); return; }
    }
    g_dirty = true;
}

static void trim(wchar_t* s) {
    size_t n = wcslen(s);
    while (n && (s[n - 1] == L' ' || s[n - 1] == L'\t' || s[n - 1] == L'\r')) s[--n] = 0;
    size_t i = 0;
    while (s[i] == L' ' || s[i] == L'\t') i++;
    if (i) memmove(s, s + i, (n - i + 1) * sizeof(wchar_t));
}

static void load(void) {
    HANDLE f = CreateFileW(g_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(f, &size) || size.QuadPart > (16 << 20)) { CloseHandle(f); return; }
    char* buf = (char*)malloc((size_t)size.QuadPart + 1u);
    DWORD got = 0;
    if (buf && ReadFile(f, buf, (DWORD)size.QuadPart, &got, NULL)) {
        buf[got] = 0;
        const int wn = MultiByteToWideChar(CP_UTF8, 0, buf, (int)got, NULL, 0);
        wchar_t* w = (wchar_t*)malloc(((size_t)wn + 1u) * sizeof(wchar_t));
        if (w) {
            MultiByteToWideChar(CP_UTF8, 0, buf, (int)got, w, wn);
            w[wn] = 0;
            for (wchar_t* line = w; line && *line;) {
                wchar_t* next = wcschr(line, L'\n');
                if (next) *next++ = 0;
                trim(line);
                wchar_t* eq = wcschr(line, L'=');
                if (line[0] && line[0] != L'#' && line[0] != L';' && eq) {
                    *eq = 0;
                    wchar_t* v = eq + 1;
                    trim(line);
                    trim(v);
                    char key[64];
                    if (WideCharToMultiByte(CP_UTF8, 0, line, -1, key, sizeof key, NULL, NULL)) put_raw(key, v);
                }
                line = next;
            }
            free(w);
        }
    }
    free(buf);
    CloseHandle(f);
    g_dirty = false;
}

bool gr_settings_open(const wchar_t* workspace) {
    wcsncpy(g_name, workspace && workspace[0] ? workspace : L"default", GR_COUNT(g_name) - 1u);
    PWSTR appdata = NULL;
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_RoamingAppData, KF_FLAG_CREATE, NULL, &appdata))) return false;
    swprintf(g_path, GR_COUNT(g_path), L"%ls\\Greedy", appdata);
    CreateDirectoryW(g_path, NULL);
    wcscat(g_path, L"\\workspaces");
    CreateDirectoryW(g_path, NULL);
    swprintf(g_path + wcslen(g_path), GR_COUNT(g_path) - wcslen(g_path), L"\\%ls.ini", g_name);
    CoTaskMemFree(appdata);
    load();
    return true;
}

static int cmp_kv(const void* a, const void* b) { return strcmp(((const Kv*)a)->key, ((const Kv*)b)->key); }

bool gr_settings_save(void) {
    if (!g_path[0]) return false;
    qsort(g_kv.items, g_kv.count, sizeof(Kv), cmp_kv);       /* sorted: groups read together, diffs stay small */
    size_t cap = 256, n = 0;
    for (size_t i = 0; i < g_kv.count; ++i) cap += 80 + wcslen(g_kv.items[i].val) * 3;
    char* out = (char*)malloc(cap);
    if (!out) return false;
    char ws[128];
    WideCharToMultiByte(CP_UTF8, 0, g_name, -1, ws, sizeof ws, NULL, NULL);
    n += (size_t)snprintf(out + n, cap - n, "# Greedy workspace \"%s\": written by the app; safe to edit while it is closed\r\n", ws);
    for (size_t i = 0; i < g_kv.count; ++i) {
        n += (size_t)snprintf(out + n, cap - n, "%s = ", g_kv.items[i].key);
        n += (size_t)WideCharToMultiByte(CP_UTF8, 0, g_kv.items[i].val, -1, out + n, (int)(cap - n), NULL, NULL) - 1u;
        n += (size_t)snprintf(out + n, cap - n, "\r\n");
    }
    /* Away from the interface when the writer runs (it reports a failure itself) */
    if (gr_writer_put(g_path, out, n)) { g_dirty = false; return true; }
    out = NULL;                                               /* the writer freed it */
    return false;
    wchar_t tmp[MAX_PATH * 2 + 8];
    swprintf(tmp, GR_COUNT(tmp), L"%ls.tmp", g_path);
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    bool ok = false;
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        ok = WriteFile(f, out, (DWORD)n, &w, NULL) && w == n && FlushFileBuffers(f);
        CloseHandle(f);
        ok = ok && MoveFileExW(tmp, g_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
    free(out);
    if (ok) g_dirty = false;
    else gr_incident(GR_INC_ERROR, 0, "settings.save", "the workspace could not be saved (error %lu)", GetLastError());
    return ok;
}

void gr_settings_close(void) {
    for (size_t i = 0; i < g_kv.count; ++i) free(g_kv.items[i].val);
    gr_vec_free(&g_kv);
}

bool gr_settings_dirty(void) { return g_dirty; }
const wchar_t* gr_settings_path(void) { return g_path; }
const wchar_t* gr_settings_workspace(void) { return g_name; }

const wchar_t* gr_set_str(const char* key, const wchar_t* def) { Kv* k = find(key); return k ? k->val : def; }

int gr_set_int(const char* key, int def) {
    const wchar_t* s = gr_set_str(key, NULL);
    wchar_t* end;
    if (!s) return def;
    long v = wcstol(s, &end, 10);
    return end != s ? (int)v : def;
}

double gr_set_num(const char* key, double def) {
    const wchar_t* s = gr_set_str(key, NULL);
    wchar_t* end;
    if (!s) return def;
    double v = wcstod(s, &end);
    return end != s ? v : def;
}

bool gr_set_bool(const char* key, bool def) {
    const wchar_t* s = gr_set_str(key, NULL);
    if (!s) return def;
    if (!_wcsicmp(s, L"true") || !wcscmp(s, L"1") || !_wcsicmp(s, L"yes")) return true;
    if (!_wcsicmp(s, L"false") || !wcscmp(s, L"0") || !_wcsicmp(s, L"no")) return false;
    return def;
}

bool gr_set_rect(const char* key, RECT* r) {
    const wchar_t* s = gr_set_str(key, NULL);
    long v[4];
    if (!s || swscanf(s, L"%ld %ld %ld %ld", &v[0], &v[1], &v[2], &v[3]) != 4 || v[2] <= v[0] || v[3] <= v[1]) return false;
    r->left = v[0]; r->top = v[1]; r->right = v[2]; r->bottom = v[3];
    return true;
}

void gr_put_str(const char* key, const wchar_t* v) { put_raw(key, v ? v : L""); }

void gr_put_int(const char* key, int v) { wchar_t s[24]; swprintf(s, 24, L"%d", v); put_raw(key, s); }

void gr_put_num(const char* key, double v) { wchar_t s[40]; swprintf(s, 40, L"%.6g", v); put_raw(key, s); }

void gr_put_bool(const char* key, bool v) { put_raw(key, v ? L"true" : L"false"); }

void gr_put_rect(const char* key, const RECT* r) {
    wchar_t s[64];
    swprintf(s, 64, L"%ld %ld %ld %ld", (long)r->left, (long)r->top, (long)r->right, (long)r->bottom);
    put_raw(key, s);
}
