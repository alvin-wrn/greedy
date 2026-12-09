<p align="center">
  <img src="assets/greedy_logo.svg" width="128" alt="Greedy logo">
</p>

<h1 align="center">Greedy</h1>

<p align="center"><b>Takes every core, every card and every channel, and puts them all to work.</b></p>

<p align="center">
  <img src="https://img.shields.io/badge/Status-Early%20Days-8A69F8?style=flat-square" alt="Status">
  <img src="https://img.shields.io/badge/Platform-Windows-555555?style=flat-square" alt="Platform">
  <img src="https://img.shields.io/badge/Language-C99-00599C?style=flat-square" alt="Language">
  <img src="https://img.shields.io/badge/Dependencies-None-8A69F8?style=flat-square" alt="Dependencies">
  <img src="https://img.shields.io/badge/Theme-Dark%20Only-131317?style=flat-square" alt="Theme">
  <img src="https://img.shields.io/badge/License-MIT-8A69F8?style=flat-square" alt="License">
</p>

---

Greedy is an audiovisual workstation for cinema, television, radio and broadcast. It is built for the sessions that make other tools sweat: thousands of nodes, hundreds of channels, many devices, many screens.

It is named for its one rule: **leave nothing on the table.** Greedy finds out what the machine has (hybrid cores, every graphics card, every screen, every video engine) and uses all of it. When there's nothing to do, it uses nothing at all.

It grew out of [RATA](https://github.com/alvin-wrn/rata), my audiovisual playground, once my ambitions outgrew it. RATA stays small and friendly. Greedy starts from zero, built for scale from its very first line.

<p align="center">
  <img src="assets/screenshot.png" width="860" alt="The Greedy main window">
</p>

> [!NOTE]
> **Early days.** What exists today is the foundation: the main window, the renderer, the hardware detection, the menus and the Performance Monitor. The engine (nodes, routing, its own ASIO layer with latency compensation across many devices) is next.

## The rules

- **C99 and Windows, nothing else.** Direct3D 11, DXGI, DirectWrite, Media Foundation and Win32. No libraries, no runtimes, no installers pulling half the internet.
- **No ceilings that don't need to exist.** Lists, maps, queues, the glyph atlas and the GPU buffers all grow. Where RATA stopped at 4096 nodes, Greedy is designed to keep going.
- **Use the hardware, don't waste it.** Work goes where it runs best. Nothing is drawn that didn't change, and nothing is computed that won't be seen.
- **Dark only.** One theme, done properly. The violet is the logo's: `#8A69F8`.
- **Everything is SVG.** The logo, the window buttons and every icon to come are drawn by Greedy's own rasteriser, sharp at any scale. Even the `.exe` icon is built from the logo at compile time.

## The window

- **No Windows frame.** A slim 30 DIP title bar with its own buttons that still behaves like any window: drag, resize from every edge and corner, snap, snap layouts on the maximise button (Windows 11), the window menu on the logo or with a right click, double click to maximise, rounded corners, and a dark border and shadow.
- **Soft hover plates** that fade in and out. The whole button takes the click, right up to the screen corner when the window is maximised. Battery saver or Windows' "animation effects" setting turns the fades off.
- **Per-monitor DPI.** It redraws sharp at every scale as it moves between screens.
- **No white flash on start.** The window stays hidden from the compositor until its first frame is ready.

## Menus and panels

- **Menus in the title bar**, after the logo: File, View, Window and Help. They open with a click, slide from one to the next as the mouse moves along the bar, and work from the keyboard too: Alt or F10 opens File, Alt plus a letter opens that menu, arrows move, Enter chooses, Esc closes.
- **Panels dock or float**, as in the big editing suites. Drag a docked panel by its header to pull it out into a window of its own; drag that window near the left or right edge of the main window to dock it there again (the spot lights up before you let go). A double click on its header, or the button beside its ✕, does the same in one step.
- **Docked**, a panel's inner edge is dragged to make it wider (up to 60% of the window). **Floating**, it is resized from every edge, stays above the main window and minimises with it. Closed, it reopens where it was.
- A floating panel draws with the main window's device, shaders, atlas and caches into a surface of its own, and redraws only what changed, like the main window.

## Performance Monitor

**Window › Performance Monitor** (Ctrl+Shift+M). For sessions that push the machine, it shows how hard each part works and how much of that is Greedy, with two minutes of history:

Every section reads the same way: the measure large, its scale small after it, **Greedy's share** at the right, and below it a graph where **Greedy's part is solid** and the rest of the system the same violet seen through. At a glance you see how busy the machine is, how much of that is Greedy, and, on the processor, how evenly the load spreads over every logical processor.

| Section | What it shows |
|---|---|
| Processor | Total use and Greedy's share, and every logical processor as a column with Greedy's part of it |
| Memory | In use, committed, and Greedy's working set and private memory |
| Graphics | Each card: its busiest engine (as Task Manager counts it), dedicated and shared memory, Greedy's part of both, and whether it draws the UI or takes the compute |
| Disk | Read and write across all disks, and Greedy's own |
| Greedy | Workers busy and queued, handles, the last frame's cost, shapes drawn and culled, and what the monitor itself costs |

Sampling runs on its own low-priority thread from Windows' performance counters, and **only while the panel is open**. Closed, it costs nothing.

Windows reports a process's processor time only as a whole, so Greedy counts its own share per logical processor itself: each of its threads (the workers, the window, the sampler) adds the cycles it used to the processor it ran on, at a cost well under a microsecond. Threads Greedy didn't create, such as the graphics driver's, can't be followed that way; the monitor says how much of Greedy's time the per-processor view accounts for.

## Rendering
- **On demand.** Idle means idle: 0 ms of CPU over 10 seconds. Frames run only while something moves, paced by the screen through a waitable swap chain with one frame of latency.
- **Only what changed is drawn again.** Every change marks a damaged area. Shapes outside it are dropped before they reach the GPU, the GPU only touches pixels inside it, and the compositor is told only about that area. Hovering a button redraws a few hundred pixels, not the window.
- **On the right card.** The interface is drawn on the card that drives the window's screen, so frames never cross between cards. If the window moves to a screen on another card, the renderer follows it. Heavy work goes to the fastest card. A lost device (driver update, removal) is rebuilt.
- **One draw per batch.** Every shape is an instanced quad shaded on the GPU: rounded rectangles, borders and lines are exact distance fields, and text and icons share one atlas. Tens of thousands of shapes cost about what a few do.
- **Text** by DirectWrite, rasterised at quarter-pixel positions and cached.
- **Only the part that changed.** A new sample redraws the panel's content and nothing else; the mouse over a menu redraws that menu; scrolling redraws the panel's body. Sections of a panel that are scrolled out of view aren't even built, and graphs cost one shape per sample whatever their size.

## Hardware detection

| Part | What Greedy finds |
|---|---|
| Processor | Brand, cores and threads, performance and efficiency cores, caches, NUMA, processor groups, and the instruction sets both the CPU and Windows allow (SSE4.2, AVX2, AVX-512…) |
| System | Memory, large pages, Windows version, mains or battery, battery saver (followed live) |
| Graphics cards | Name and memory, which card is fastest and which uses least power, as Windows ranks them |
| Screens | Resolution, exact refresh rate (59.94 stays 59.94), scale, HDR and its brightness, and the card that drives each one |
| Video engines | Hardware encoders per card (H.264, HEVC, AV1, VP9), the formats each card decodes, and each card's Direct3D level. Looked up on a worker, only when first needed, so a sleeping discrete card isn't woken at start-up |

Workers: one per hardware thread of the performance cores, less one for the window.

Everything found is written to `bin\greedy.log`, together with the start-up timeline.

## Measured

On a Ryzen 7 4800H with a Radeon iGPU and an RTX 3050, Windows 11 25H2:

| | |
|---|---|
| Window on screen | ~150 ms after the process starts |
| First frame | ~3 ms of CPU |
| Average frame | ~0.1 ms of CPU |
| Redrawn while hovering | 2.7% of the window on average |
| Idle | 0 ms of CPU over 10 s |
| Performance Monitor open | ~220 ms of CPU per minute (0.4% of one thread), ~2 ms per sample |
| Performance Monitor floating | ~31 ms of CPU over 10 s |
| Performance Monitor closed | 0 ms of CPU over 10 s |
| Menus opened and closed | 0 pixels left different afterwards |

## Layout

```
src/
  base/   containers, clock, log, worker pool, per-processor accounting: what every part uses
  hw/     hardware detection and live performance sampling
  gfx/    device, swap chain, canvas, atlas, shaders, text, SVG
  ui/     theme, icons, widgets, title bar, menus, docked panels, status bar, Performance Monitor
  app/    start-up, the frameless window, floating panel windows, the loop
res/      manifest and resources
tools/    gr_mkicon: builds greedy.ico from the logo with the app's own rasteriser
assets/   logo and screenshot
```

## Building

Needs [w64devkit](https://github.com/skeeto/w64devkit) (GCC and windres) on `PATH`, or its `bin` folder in `GREEDY_TOOLCHAIN`.

```
build.bat
```

The result is `bin\greedy.exe`. It targets x86-64-v2 (SSE4.2, POPCNT), which Windows 11 24H2 itself already requires.

## License

[MIT](LICENSE)
