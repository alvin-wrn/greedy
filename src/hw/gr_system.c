#include "hw/gr_system.h"
#include <windows.h>
#include <string.h>

typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);

void gr_system_power(GrSystem* s) {
    SYSTEM_POWER_STATUS p;
    s->on_ac = true; s->battery = false; s->saver = false; s->battery_pct = -1;
    if (!GetSystemPowerStatus(&p)) return;
    s->on_ac       = p.ACLineStatus != 0;           /* 255 (unknown) counts as mains */
    s->battery     = p.BatteryFlag != 128 && p.BatteryFlag != 255;
    s->saver       = p.SystemStatusFlag == 1;
    s->battery_pct = p.BatteryLifePercent <= 100 ? p.BatteryLifePercent : -1;
}

void gr_system_detect(GrSystem* s) {
    memset(s, 0, sizeof(*s));
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    if (GlobalMemoryStatusEx(&m)) { s->ram_total = m.ullTotalPhys; s->ram_free = m.ullAvailPhys; }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    s->page = si.dwPageSize;
    s->large_page = GetLargePageMinimum();

    /* GetVersionEx lies to programs without the right manifest entries; RtlGetVersion does not */
    RtlGetVersionFn rtl = (RtlGetVersionFn)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOW v;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    if (rtl && rtl(&v) == 0) { s->os_major = v.dwMajorVersion; s->os_minor = v.dwMinorVersion; s->os_build = v.dwBuildNumber; }

    gr_system_power(s);
}
