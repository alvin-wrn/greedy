#include "app/gr_app.h"
#include "base/gr_clock.h"
#include "base/gr_log.h"
#include "base/gr_path.h"
#include <wchar.h>

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev;
    (void)cmd;
    gr_clock_init();
    wchar_t log[MAX_PATH * 2];
    swprintf(log, sizeof log / sizeof log[0], L"%lsgreedy.log", gr_exe_dir());
    gr_log_open(log);
    gr_log("Greedy   started %.1f ms after the process was created", gr_clock_process_ms());
    int r = gr_app_run(inst, show);
    gr_log("Greedy   closed");
    gr_log_close();
    return r;
}
