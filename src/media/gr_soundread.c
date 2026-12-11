#include "media/gr_soundread.h"
#include "media/gr_audiofile.h"
#include <windows.h>
#include <objbase.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAGIC 0x53524752u             /* "GRRS" */
#define PIPE  (1u << 20)

typedef struct Head { uint32_t magic, bad; int32_t ch; uint32_t pad; double rate, secs; wchar_t text[96]; } Head;   /* text: the format, or why not */

struct GrSoundRead {
    HANDLE        pipe, proc, job;
    volatile LONG stop;
    GrAudioFile*  here;                /* decoded in this process */
    int           ch;
    const float*  left;                /* of the last piece decoded here, not taken yet */
    int64_t       left_n;
    float*        tmp, *cut;           /* for a history */
};

static const wchar_t* keep(const wchar_t* s) {
    /* Reasons outlive the reader: one of each kept */
    static wchar_t why[8][96];
    static SRWLOCK lock = SRWLOCK_INIT;
    static int next;
    AcquireSRWLockExclusive(&lock);
    const wchar_t* out = NULL;
    for (int i = 0; i < 8 && !out; ++i) if (!wcscmp(why[i], s)) out = why[i];
    if (!out) { wcsncpy(why[next], s, 95); out = why[next]; next = (next + 1) % 8; }
    ReleaseSRWLockExclusive(&lock);
    return out;
}

static bool pipe_read(GrSoundRead* r, void* out, DWORD n) {
    for (DWORD at = 0; at < n;) {
        DWORD got = 0;
        if (r->stop || !ReadFile(r->pipe, (uint8_t*)out + at, n - at, &got, NULL) || !got) return false;
        at += got;
    }
    return true;
}

static bool start(GrSoundRead* r, const wchar_t* path) {
    wchar_t exe[MAX_PATH];
    const DWORD len = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!len || len >= MAX_PATH) return false;
    const wchar_t* base = wcsrchr(exe, L'\\');
    if (!base || _wcsnicmp(base + 1, L"greedy", 6)) return false;      /* a test tool: it has no such mode */
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE wr = NULL;
    if (!CreatePipe(&r->pipe, &wr, &sa, PIPE)) return false;
    SetHandleInformation(r->pipe, HANDLE_FLAG_INHERIT, 0);
    /* It inherits the pipe's writing end and nothing else of Greedy's */
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = wr;
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(size);
    wchar_t* cmd = (wchar_t*)malloc((wcslen(path) + MAX_PATH + 64) * sizeof(wchar_t));
    bool ok = si.lpAttributeList && cmd && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    if (ok) {
        wcscpy(cmd, L"\"");
        wcscat(cmd, exe);
        wcscat(cmd, L"\" --decode-sound \"");
        wcscat(cmd, path);
        wcscat(cmd, L"\"");
        ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &wr, sizeof wr, NULL, NULL) &&
             CreateProcessW(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &si.StartupInfo, &pi);
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }
    free(si.lpAttributeList);
    free(cmd);
    CloseHandle(wr);
    if (!ok) { CloseHandle(r->pipe); r->pipe = NULL; return false; }
    /* It never outlives Greedy, and can't take the machine's memory with it */
    r->job = CreateJobObjectW(NULL, NULL);
    if (r->job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        memset(&li, 0, sizeof li);
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        li.ProcessMemoryLimit = (SIZE_T)1 << 30;
        SetInformationJobObject(r->job, JobObjectExtendedLimitInformation, &li, sizeof li);
        AssignProcessToJobObject(r->job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    r->proc = pi.hProcess;
    return true;
}

GrSoundRead* gr_soundread_open(const wchar_t* path, GrSoundInfo* info, const wchar_t** why) {
    *why = L"This file can't be read here";
    memset(info, 0, sizeof *info);
    GrSoundRead* r = (GrSoundRead*)calloc(1, sizeof *r);
    if (!r) return NULL;
    if (start(r, path)) {
        Head h;
        if (!pipe_read(r, &h, sizeof h) || h.magic != MAGIC) { *why = L"The decoder failed on this file"; gr_soundread_close(r); return NULL; }
        h.text[95] = 0;
        if (h.bad) { *why = keep(h.text); gr_soundread_close(r); return NULL; }
        if (h.ch < 1 || h.ch > 64 || !(h.rate > 0.0)) { gr_soundread_close(r); return NULL; }
        info->channels = h.ch;
        info->rate = h.rate;
        info->seconds = h.secs;
        wcscpy(info->format, h.text);
    } else {
        if (!(r->here = gr_audiofile_open(path, why))) { free(r); return NULL; }
        info->channels = gr_audiofile_channels(r->here);
        info->rate = gr_audiofile_rate(r->here);
        info->seconds = gr_audiofile_seconds(r->here);
        wcsncpy(info->format, gr_audiofile_format(r->here), 95);
    }
    r->ch = info->channels;
    *why = NULL;
    return r;
}

int64_t gr_soundread_next(GrSoundRead* r, float* out, int64_t cap) {
    const size_t frame = (size_t)r->ch * sizeof(float);
    if (r->here) {
        for (int idle = 0; !r->left_n; ++idle) {
            const int64_t n = r->stop ? -1 : gr_audiofile_next(r->here, &r->left);
            if (n <= 0) return n;
            r->left_n = r->left ? n : 0;
            if (idle > 100000) return -1;
        }
        const int64_t n = GR_MIN(cap, r->left_n);
        memcpy(out, r->left, (size_t)n * frame);
        r->left += n * r->ch;
        r->left_n -= n;
        return n;
    }
    /* Whatever has come, down to a whole frame */
    uint8_t* o = (uint8_t*)out;
    DWORD have = 0;
    const DWORD want = (DWORD)GR_MIN((size_t)cap * frame, (size_t)PIPE / frame * frame);
    while (have < frame) {
        DWORD got = 0;
        if (r->stop) return -1;
        if (!ReadFile(r->pipe, o + have, want - have, &got, NULL) || !got) {
            /* It ended: well, or not */
            DWORD code = 1;
            if (r->stop || WaitForSingleObject(r->proc, 2000) != WAIT_OBJECT_0 || !GetExitCodeProcess(r->proc, &code)) return -1;
            return code == 0 ? 0 : -1;
        }
        have += got;
        if (have >= frame && have % frame) {                            /* the pipe cut a frame: the rest of it */
            const DWORD rest = (DWORD)(frame - have % frame);
            if (!pipe_read(r, o + have, rest)) return -1;
            have += rest;
        }
    }
    return (int64_t)(have / frame);
}

void gr_soundread_stop(GrSoundRead* r) {
    if (!r) return;
    InterlockedExchange(&r->stop, 1);
    if (r->proc) TerminateProcess(r->proc, 2);                       /* its end of the pipe closes: a read waiting ends */
}

void gr_soundread_close(GrSoundRead* r) {
    if (!r) return;
    if (r->proc) { TerminateProcess(r->proc, 2); CloseHandle(r->proc); }
    if (r->job) CloseHandle(r->job);
    if (r->pipe) CloseHandle(r->pipe);
    gr_audiofile_close(r->here);
    free(r->tmp);
    free(r->cut);
    free(r);
}

bool gr_soundread_apart(const GrSoundRead* r) { return r && r->proc; }

int64_t gr_soundread_scope(GrSoundRead* r, GrScope* s) {
    enum { N = 8192 };
    if (!r->tmp && !(r->tmp = (float*)malloc((size_t)N * (size_t)r->ch * sizeof(float)))) return -1;
    const int64_t n = gr_soundread_next(r, r->tmp, N);
    if (n <= 0) return n;
    const int k = gr_scope_channels(s);
    if (k == r->ch) { gr_scope_push(s, r->tmp, n); return n; }
    if (!r->cut && !(r->cut = (float*)malloc((size_t)N * (size_t)k * sizeof(float)))) return -1;
    for (int64_t i = 0; i < n; ++i)
        for (int c = 0; c < k; ++c) r->cut[i * k + c] = c < r->ch ? r->tmp[i * r->ch + c] : 0.0f;
    gr_scope_push(s, r->cut, n);
    return n;
}

/* ---- The other side ------------------------------------------------------------------------------- */

static bool pipe_write(HANDLE h, const void* p, size_t n) {
    while (n) {
        DWORD did = 0;
        if (!WriteFile(h, p, (DWORD)GR_MIN(n, (size_t)PIPE), &did, NULL)) return false;
        p = (const uint8_t*)p + did;
        n -= did;
    }
    return true;
}

int gr_soundread_main(const wchar_t* path) {
    /* A crash here is quiet: Greedy sees the pipe end */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return 3;
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) return 4;
    Head h;
    memset(&h, 0, sizeof h);
    h.magic = MAGIC;
    const wchar_t* why = NULL;
    GrAudioFile* f = gr_audiofile_open(path, &why);
    if (!f) {
        h.bad = 1;
        wcsncpy(h.text, why ? why : L"This file can't be read here", 95);
        pipe_write(out, &h, sizeof h);
        return 0;
    }
    h.ch = gr_audiofile_channels(f);
    h.rate = gr_audiofile_rate(f);
    h.secs = gr_audiofile_seconds(f);
    wcsncpy(h.text, gr_audiofile_format(f), 95);
    int64_t n = pipe_write(out, &h, sizeof h) ? 1 : 0;
    const float* p;
    while (n && (n = gr_audiofile_next(f, &p)) > 0)
        if (p && !pipe_write(out, p, (size_t)n * (size_t)h.ch * sizeof(float))) break;    /* nobody reads any more */
    gr_audiofile_close(f);
    return n < 0 ? 5 : 0;
}
