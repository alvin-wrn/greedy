#ifndef GR_BUSES_H
#define GR_BUSES_H

/* Greedy's buses: each one an ASIO driver programs can open (asio/gr_asio_driver.c), up to
   GR_BUS_MAX (1 024) of them, 1 to 1 024 channels each way, up to GR_BUS_CLIENTS (64) programs at once or one alone.

   This is the function, no interface: buses are made, changed and removed here (changes apply live; a
   program is asked to reset only when it must reopen: channels, sample format, buffer, rate); the
   settings are kept in HKCU\Software\Greedy\Buses so a driver knows them before Greedy starts.

   A service thread keeps every bus alive: it publishes the bus's clock line (from the master clock, so
   every medium shares one timeline), moves the send forward, reads what each program plays, keeps the
   meters, and notices programs that went. How each bus takes part in the coordination of latencies
   (coordinated, fast, deliberately delayed) is its timing setting; the margins that follow from it are
   published to its programs, and can be set by the coordinator (gr_bus_set_margins).

   Listing buses among the system's ASIO drivers is the one step that needs an administrator: one
   prompt per change, done by Greedy itself started elevated (gr_buses_register_main). */

#include "asio/gr_bus_shm.h"
#include <windows.h>

typedef struct GrBusInfo {
    uint32_t    bus;
    GrBusConfig cfg;
    int         clients;                    /* programs on it now */
    bool        registered;                 /* listed among the system's ASIO drivers, under its name */
    uint32_t    send_margin, ret_margin, delay;   /* frames, as published */
} GrBusInfo;

typedef struct GrBusClientInfo {
    uint32_t slot, pid;
    wchar_t  exe[48];
    uint32_t rate, buffer, format;
    uint32_t dropouts;
    bool     running;
    double   lat_in_ms, lat_out_ms;         /* bus timeline, as the driver says */
    float    peak;                          /* the loudest it played since the last call */
} GrBusClientInfo;

/* The mixer's hook, on the service thread: fill the send for bus frames [frame, frame + frames), and take
   what the bus's programs played, summed, for [frame - lag, frame - lag + frames), lag = ret_margin + delay
   (gr_bus_get). Without a hook the send is silence. The send arrives cleared: write the channels that sound,
   the rest stay silent and cost nothing downstream. A channel nothing played into reads as zeros. frames is
   at most GR_BUS_BLOCK (a pass calls once per block it touches). */
typedef void (*GrBusProcess)(void* ctx, uint32_t bus, int64_t frame, float* const* send, uint32_t send_ch,
                             const float* const* ret, uint32_t ret_ch, uint32_t frames);

bool gr_buses_start(void);
void gr_buses_stop(void);
void gr_buses_set_process(GrBusProcess fn, void* ctx);

int  gr_buses_list(uint32_t* out, int cap);                     /* bus numbers, in order */
bool gr_bus_get(uint32_t bus, GrBusInfo* out);
int  gr_bus_add(const GrBusConfig* cfg);                        /* NULL: defaults; -1: all taken */
bool gr_bus_set(uint32_t bus, const GrBusConfig* cfg);
bool gr_bus_remove(uint32_t bus);
int  gr_bus_clients(uint32_t bus, GrBusClientInfo* out, int cap);
/* The loudest samples per channel since the last call (send and summed returns) */
int  gr_bus_meters(uint32_t bus, float* in, int in_cap, float* out, int out_cap);
/* What the program in one slot plays into each of the bus's outputs: the loudest since the last call. The
   first call starts keeping these for that bus (a few hundred KB), so only views that show them pay.
   slot GR_BUS_SEND_LEVELS: what Greedy sends, per input channel. Only these views read them: they are not
   shared with gr_bus_meters' readers. */
#define GR_BUS_SEND_LEVELS GR_BUS_CLIENTS
int  gr_bus_client_levels(uint32_t bus, uint32_t slot, float* out, int cap);
/* The coordinator's say, in frames: how far behind now programs read the send, how far behind now
   Greedy reads what they play, and a deliberate delay both ways. UINT32_MAX: from the timing setting. */
void gr_bus_set_margins(uint32_t bus, uint32_t send_margin, uint32_t ret_margin, uint32_t delay);

/* Views that show meters: while any watches, the service posts gr_buses_topic() about 30 times a second */
void     gr_buses_watch(bool on);
uint32_t gr_buses_topic(void);

/* The service's worst gap between passes since the last call, in ms (what the margins must cover) */
double gr_buses_worst_gap_ms(void);
/* The service's load since the last call (both reset it, with gr_buses_worst_gap_ms): its passes, the work
   in each (mean and worst, µs), the worst gap between two (ms) and how many came half a pass late or worse */
typedef struct GrBusLoad { uint64_t passes, late; double pass_mean_us, pass_max_us, gap_max_ms; } GrBusLoad;
void   gr_buses_load(GrBusLoad* out);

bool gr_buses_registration_needed(void);
bool gr_buses_register(HWND owner);         /* starts the elevated step; false: couldn't */
bool gr_buses_registering(void);
/* The elevated process: greedy.exe --asio-register <dir> <list file>; returns its exit code */
int  gr_buses_register_main(int argc, wchar_t** argv);

#endif
