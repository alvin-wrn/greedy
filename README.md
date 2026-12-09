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
</p>

---

Greedy is an audiovisual workstation for cinema, television, radio and broadcast. It is built for the sessions that make other tools sweat: thousands of nodes, hundreds of channels, many devices, many screens.

It is named for its one rule: **leave nothing on the table.** Greedy finds out what the machine has (hybrid cores, every graphics card, every screen, every video engine) and uses all of it. When there's nothing to do, it uses nothing at all.

It grew out of [RATA](https://github.com/alvin-wrn/rata), my audiovisual playground, once my ambitions outgrew it. RATA stays small and friendly. Greedy starts from zero, built for scale from its very first line.

<p align="center">
  <img src="assets/screenshot.png" width="860" alt="The Greedy main window">
</p>

> [!NOTE]
> **Early days.** What exists today is the foundation: the main window, the renderer and the hardware detection. The engine (nodes, routing, its own ASIO layer with latency compensation across many devices) is next.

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

## Rendering

- **On demand.** Idle means idle: 0 ms of CPU over 10 seconds. Frames run only while something moves, paced by the screen through a waitable swap chain with one frame of latency.
- **Only what changed is drawn again.** Every change marks a damaged area. Shapes outside it are dropped before they reach the GPU, the GPU only touches pixels inside it, and the compositor is told only about that area. Hovering a button redraws a few hundred pixels, not the window.
- **On the right card.** The interface is drawn on the card that drives the window's screen, so frames never cross between cards. If the window moves to a screen on another card, the renderer follows it. Heavy work goes to the fastest card. A lost device (driver update, removal) is rebuilt.
- **One draw per batch.** Every shape is an instanced quad shaded on the GPU: rounded rectangles, borders and lines are exact distance fields, and text and icons share one atlas. Tens of thousands of shapes cost about what a few do.
- **Text** by DirectWrite, rasterised at quarter-pixel positions and cached.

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

## Layout

```
src/
  base/   containers, clock, log, worker pool: what every part uses
  hw/     hardware detection
  gfx/    device, swap chain, canvas, atlas, shaders, text, SVG
  ui/     theme, icons, title bar, status bar
  app/    start-up, the frameless window, the loop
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
