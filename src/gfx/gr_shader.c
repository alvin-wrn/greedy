#include "gfx/gr_shader.h"
#include "base/gr_log.h"
#include <windows.h>
#include <d3dcommon.h>
#include <stdlib.h>
#include <string.h>

typedef HRESULT (WINAPI* D3DCompileFn)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                       UINT, UINT, ID3DBlob**, ID3DBlob**);

#define COMPILE_OPT3 (1u << 15)                  /* D3DCOMPILE_OPTIMIZATION_LEVEL3 */

/* Loaded once, whichever thread asks first (shaders compile on workers and the window's thread at once) */
static D3DCompileFn g_fn;
static BOOL CALLBACK load_compiler(PINIT_ONCE once, PVOID arg, PVOID* ctx) {
    (void)once; (void)arg; (void)ctx;
    HMODULE m = LoadLibraryExW(L"d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (m) g_fn = (D3DCompileFn)(void*)GetProcAddress(m, "D3DCompile");
    if (!g_fn) gr_log("Shaders  d3dcompiler_47.dll is missing");
    return TRUE;
}

static D3DCompileFn compiler(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, load_compiler, NULL, NULL);
    return g_fn;
}

bool gr_shader_compile(const char* src, const char* entry, const char* target, GrBytecode* out) {
    memset(out, 0, sizeof(*out));
    D3DCompileFn fn = compiler();
    if (!fn) return false;
    ID3DBlob* code = NULL;
    ID3DBlob* err = NULL;
    HRESULT hr = fn(src, strlen(src), "greedy", NULL, NULL, entry, target, COMPILE_OPT3, 0, &code, &err);
    if (FAILED(hr)) {
        gr_log("Shaders  %s failed: %s", entry, err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "unknown error");
        GR_RELEASE(err);
        GR_RELEASE(code);
        return false;
    }
    GR_RELEASE(err);
    out->size = code->lpVtbl->GetBufferSize(code);
    out->data = malloc(out->size);
    if (out->data) memcpy(out->data, code->lpVtbl->GetBufferPointer(code), out->size);
    GR_RELEASE(code);
    return out->data != NULL;
}

void gr_bytecode_free(GrBytecode* b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}
