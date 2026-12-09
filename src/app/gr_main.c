#include "app/gr_app.h"
#include "base/gr_clock.h"
#include "base/gr_fault.h"
#include "base/gr_incident.h"
#include "base/gr_log.h"
#include "base/gr_mclock.h"
#include "base/gr_path.h"
#include <shellapi.h>
#include <wchar.h>

/* The core comes up first, in this order: time (everything is stamped with it), the text log, fault
   isolation (from here on a crash leaves a dump and an incident), the incident log. */
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev;
    (void)cmd;
    gr_clock_init();
    gr_mclock_init();
    wchar_t path[MAX_PATH * 2];
    swprintf(path, GR_COUNT(path), L"%lsgreedy.log", gr_exe_dir());
    gr_log_open(path);
    gr_log("Greedy   started %.1f ms after the process was created", gr_clock_process_ms());
    swprintf(path, GR_COUNT(path), L"%lsdumps", gr_exe_dir());
    gr_fault_init(path);
    swprintf(path, GR_COUNT(path), L"%lsincidents.jsonl", gr_exe_dir());
    gr_incident_open(path);

    /* -workspace <name>: the settings of another position (playout, ingest...) */
    const wchar_t* workspace = L"default";
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i + 1 < argc; ++i)
        if (!_wcsicmp(argv[i], L"-workspace") || !_wcsicmp(argv[i], L"--workspace")) workspace = argv[i + 1];

    int r = gr_app_run(inst, show, workspace);
    if (argv) LocalFree(argv);
    gr_log("Greedy   closed");
    gr_incident_close();
    gr_log_close();
    return r;
}
