# Greedy

Audio and video for cinema, television, radio and broadcast, built to carry very large sessions.
Pure C99, no dependencies beyond Windows itself.

> Early stage: the main window, the renderer and the hardware detection are in place. The engine comes next.

## Principles

- **C99 and Windows only.** Direct3D 11, DXGI, DirectWrite, Media Foundation and Win32. No libraries, no runtimes.
- **Built for scale from the start.** No fixed limits where none are needed: lists, maps, queues, the glyph atlas and the GPU buffers all grow.
- **Uses the machine it runs on.** Greedy detects the processor (hybrid cores included), memory, power source, every graphics card, every screen and the video hardware, and acts on it.
- **Dark only.** The main colour is the logo's violet, `#8A69F8`.
- **SVG icons** for the logo, the window buttons and everything to come, drawn by Greedy's own rasteriser.

## The window

- No Windows frame: a 30 DIP title bar with its own buttons. It still behaves like any Windows window: resize from every edge, snap, snap layouts on the maximise button (Windows 11), the window menu on the logo or with a right click, double click to maximise, rounded corners, and a dark border and shadow.
- Hover plates fade in and out. The whole button takes the click, right up to the screen corner when the window is maximised. Battery saver or Windows' "animation effects" setting turns the fades off.
- Per-monitor DPI: it redraws sharp at every scale while moving between screens. The window buttons snap to the pixel grid.
- Opens without a white flash: the window stays hidden from the compositor until its first frame is drawn.

## Rendering

- **On demand.** With nothing changing, the process uses no CPU (measured: 0 ms over 10 s idle). A change marks a damaged area; frames run only while something animates, paced by the screen through a waitable swap chain with one frame of latency.
- **On the right card.** The interface is drawn on the card that drives the window's screen, so frames never cross between cards. When the window moves to a screen driven by another card, the renderer moves with it; heavy work goes to the fastest card. A device that is lost (driver update, removal) is rebuilt.
- **One draw per batch.** Every shape is an instanced quad shaded on the GPU: rounded rectangles, borders and lines are exact distance fields; text and icons come from one 8-bit atlas. Tens of thousands of shapes cost about what a few do.
- **Text** with DirectWrite, rasterised in grayscale at quarter-pixel positions and cached in the atlas.
- **Flip-model swap chain** with dirty rectangles, so the compositor only recomposes what changed. Nothing is drawn while the window is minimised or hidden.

## Hardware detection

| Part | What Greedy finds |
|---|---|
| Processor | Brand, cores, threads, performance and efficiency cores, caches, NUMA, processor groups, and the instruction sets both the CPU and Windows allow (SSE4.2, AVX2, AVX-512…) |
| System | Memory, large pages, Windows version, mains or battery, battery saver (followed live) |
| Graphics cards | Name, memory, Direct3D level, which one is fastest and which uses least power, as Windows ranks them |
| Screens | Resolution, exact refresh rate, scale, HDR and its brightness, and the card that drives each one |
| Video hardware | Hardware encoders per card (H.264, HEVC, AV1, VP9) and the formats each card decodes. Found on a worker thread, after the window is up |

Workers: one per hardware thread of the performance cores, less one for the window.

Everything found is written to `bin\greedy.log`, with the start-up timeline.

## Measured (Ryzen 7 4800H, Radeon iGPU + RTX 3050, Windows 11 25H2)

| | |
|---|---|
| Window on screen | 175 ms after the process starts |
| First frame | 1.9 ms of CPU |
| Frames | 0.18 ms of CPU on average |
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
assets/   the logo
```

## Building

Needs [w64devkit](https://github.com/skeeto/w64devkit) (GCC and windres) on `PATH`, or its `bin` folder in `GREEDY_TOOLCHAIN`.

```
build.bat
```

The result is `bin\greedy.exe`. It is built for x86-64-v2 (SSE4.2, POPCNT), which Windows 11 24H2 itself requires.
