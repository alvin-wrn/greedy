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
> **Early days.** What exists today is the foundation (the main window, the renderer, the hardware detection, the real-time core, the menus and panels), the I/O Browser, the Media Browser, Greedy's own ASIO buses, the production model and the Scene Composer. The live compositor and mixer that put real pictures and sound through the scenes (nodes, routing, latency compensation across every device) are next.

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
- **Four zones, stacks of tab groups**, as in the big editing suites: left, right, bottom and center. Each bottom corner belongs to the bottom zone (it runs under that side: room for timelines) or to the side (it runs the whole height), each on its own: where the two lines meet, a handle shows under the mouse, and a click hands the corner over. Nothing is undocked; the choice is kept with the workspace. Each zone holds a stack of groups (the bottom one side by side), and each group has its own tabs, with no limit on how many. **The sides take columns:** up to eight side by side, each its own stack.
- **One selection, one Properties panel.** What is selected in any browser (a bus, a device, a file) is Greedy's selection, and **Window › Properties** (Ctrl+Shift+R) shows everything about it. It works like a tool's details panel: the browsers stay lists, and editing happens in one place. Its sections fold and stay folded. Selecting a Greedy bus brings Properties up.
- **Panels dock or float.** Drag a tab or a group's header out to pull it into a window of its own, which can go anywhere. Dragged over the main window it turns see-through and shows where it would go: on a group's header it joins its tabs; near a group's top or bottom edge (left or right in the bottom zone) it becomes a new group above or below; near the left or right edge of a side group it becomes a new column beside it; near an edge of the main window it opens that zone; on the target in the middle it takes the center. Anywhere else it just floats, and with Ctrl held it never docks. The button beside its ✕ sends it back to the zone it came from, or out again.
- **Every line between parts is dragged:** a zone's inner edge (it widens the innermost column), the line between two columns (one gives what the other takes), and the line between two groups of a stack. **Floating**, a window is resized from every edge, stays above the main window and minimises with it. Closed, a panel reopens where it was, and the whole arrangement comes back with the workspace.
- A floating panel draws with the main window's device, shaders, atlas and caches into a surface of its own, and redraws only what changed, like the main window.
- **Tooltips.** Rest the pointer on a control for about half a second and a card says what it is and what it does (a bold name, then a line or two); moving to the next control while one shows brings its card at once. They never cover the control, flip above it near the bottom and stay inside the window. Panels attach a tip to any hit region (`gr_hit_tip`), so every button, tab, tally and property name can explain itself.
- **Narrow panels stay usable.** Bars lay their controls out by priority (`gr_bar_fit`): what doesn't fit goes behind a **⋯** button that opens the rest as a menu, flexible parts (a strip, a readout) shrink first, nothing overlaps. Multi-column panels fold into fewer columns, then tabs; tool strips wrap onto a second row.

## Scene Composer

**Window › Scene Composer** (Ctrl+Shift+C), at the bottom by default, under the Preview. Where scenes are built and switched, laid out as a vision mixer's desk around a layout editor. It edits the plan; the Preview shows the result.

- **A production** behind it (`src/scene`): sources, scenes, layers, banks and tasks, each with an id, saved a second after a change to `%APPDATA%\Greedy\productions\<workspace>.greedy` (plain text, written atomically; a damaged file is kept aside and never saved over), so every position (playout, ingest...) keeps its own.
- **Sources from the raw signal up.** A source is a device (by kind and key, as the I/O Browser finds it), a file, another scene, a matte, a title or a replay, and keeps what its signal is: size, frame rate, pixel format, channels, sample rate, latency. **Spares:** a device can have spare devices in order; when it goes missing the first spare present takes over, and the source does not switch back by itself in the middle of a show.
- **Layers** place a source on the canvas: position, size, rotation, crop, opacity, blend (normal, add, multiply, screen, luma key, chroma key with its colour and tolerance), shown, locked, and for sound gain, pan, mute and a delay, its fades and whether it lines up with the rest. **Scenes nest:** a scene dragged from the list onto the stage goes in as a layer, at half size where it was dropped; its crop becomes a clip, loops are refused, sixteen levels deep.
- **Adding media:** **Add to scene**, at the top of the Layers column, lists everything that can go in: screens, windows, cameras, microphones, buses and loopbacks as the I/O Browser finds them, the file selected in the Media Browser or **Browse for a file…**, Greedy's graphics (lower third, full screen, ticker, score, clock, bug) and a colour matte, and the other scenes to nest. Dragging from the browsers works too, onto the stage or into the layer list, between the two layers it should go between.
- **Layouts:** **Layout ▾** over the stage places the scene's picture layers in one click: full, side by side, stacked, picture-in-picture in any corner, a main picture with others to its right or below, or a grid (a short last row is centred). Each picture is fitted or fills its cell (cropped evenly), inside the title-safe margins or edge to edge. Titles and locked layers stay where they are. The arithmetic is `scene/gr_layout`, tested apart from the interface.
- **Rulers and guides:** rulers along the top and left in the scene's pixels, their steps chosen to stay readable at any size. Drag from a ruler to pull a guide; drag a guide to move it, off the stage to remove it. Layers stick to guides, to the centre lines and to each other. **Guides ▾** shows or hides them, turns sticking off, adds centre lines or the rule of thirds, or clears them; guides are saved with the scene.
- **Fits any width:** three columns (scenes, stage, layers) when wide, the stage with a Layers/Scenes column when narrower, tabs (Stage, Layers, Scenes) when narrow; the bar's controls give way by priority into **⋯**. Every control has a tooltip.
- **The stage:** every layer's box, coloured by kind (devices blue, files green, nested scenes amber, titles violet, missing ones flagged), with the safe areas (93% and 90%). Click to select (again on a stack to reach the one below), drag to move, eight handles to resize (corners keep the shape, Shift frees it); edges stick to the canvas' edges and centre and to the other layers' edges and centres, with a guide where they meet (Alt: no sticking); arrows nudge a pixel, Shift ten. Under it: the scene, its size, rate, layers, and how late its output is after capture and how much is held back to line it up (from the latency solver).
- **Scenes are handled like files:** right-click one (or the empty part of the list) for its menu, double-click or F2 to rename it, Ctrl+C, Ctrl+V and Ctrl+D to copy, paste and duplicate it, Delete to remove it, drag it (or Ctrl+↑ ↓) to put it elsewhere in the list; the same is under the list as icons. A scene that is live can't be deleted, and it says so. Layers work the same way, and can be pasted into another scene.
- **What is live:** the live scene carries a red **LIVE** mark in the list, and that is all there is to know. **Go live** (Space) takes the scene being looked at live with the transition chosen in the bar; Enter takes it with a cut; each row has its own **Go live** under the mouse. While it runs, the button shows how far it is. Dragging a scene onto the Preview, or **See it in the Preview** in its menu, shows it there; a scene with nothing to see says why instead of showing black.
- **Transitions:** cut, mix, dip to a colour, wipe, push and stinger, with a duration (drag, wheel or ±). **Key points** opens the transition's progress, from the scene that is live to the new one, against its time: ready-made shapes (even, smooth, slow start, slow end, pause midway), or click to add a key point, drag it, double-click to remove it. A line shows where a running transition is. The shape is saved with the production.
- **Titles** for television and sport: lower third, full screen, ticker, score, clock and bug, each a template filled from its fields (name, role, teams, scores, text...). Their fields are edited in Properties and set live by tasks.
- **Replays:** a source can replay another, keeping its last seconds, with marks and a playback speed.
- **Tasks** are built and run in their own window (see [Timeline](#timeline) below). Properties still shows a selected task's parameters and steps as editable lines, the scene it is for, and **Run live** with arguments separated by `;`.
- **Properties edits all of it:** a selected layer shows every property of the layer and of its source, each with the control it needs (numbers scrubbed by dragging, Shift finer, Ctrl coarser, the wheel steps them, a click types; switches; segmented choices; colours with their swatch; a source or a scene chosen from a list). A task shows its parameters and its steps as editable lines (`action | target | property | value`), added and removed in place.

**Undo.** Ctrl+Z and Ctrl+Y (or the **Edit** menu) undo and redo whatever was changed in the production: scenes, layers, tasks, points, names, the mixer, the processing. A drag or a run of keys is one step. What is on air stays as it is, and an undo that would take away the scene on air is refused. The model is `scene/gr_undo`.

**Live and Preparation.** Over the stage, **Live** edits the scene as it is shown: every change is seen at once. **Preparation** edits a copy no one sees (the stage says **PREPARING · NOT LIVE**, the scene list marks it ●) and **Send to live** swaps it in at once, in one step; **Discard** drops it. Copies never show up in lists, tasks or Properties' choices. The model is `scene/gr_scene` (draft, send, discard), checked apart from the interface.

**Design elements**, drawn in the scene itself:

- **Shapes and text:** rectangles (each corner its own radius), ellipses, polygons, stars and text, drawn with their tools (**V** select, **R**, **E**, **P**, **S**, **T**) by dragging on the stage; the new shape lands inside the selected group.
- **Layers as a tree:** groups fold, each row has its eye and lock, rows are dragged to reorder or onto a group to go inside it. Ctrl+click adds to the selection, Shift+click a range, a drag on empty stage selects by area; a click picks a group, a double click reaches inside. Ctrl+G groups, Ctrl+Shift+G ungroups, Delete removes, Ctrl+A selects all.
- **Aligning and spacing** to the selection, to the container or to a reference layer; one layer alone goes against its group, or the canvas (**To ▾**), rotated layers included.
- **Paint:** fill and stroke each none, a colour or a gradient (linear, radial, angle, diamond; up to 8 stops; angle, centre, scale). Strokes inside, centred or outside, with joins, caps, miter and dashes. Blend modes, opacity, blur.
- **Effects:** drop and inner shadow, outer and inner glow. Each is made from the shape itself, never from another effect's output, so a chain never processes an already processed signal.
- **Processors:** right-click a layer, then **Processors…** (or **fx** under the list): a floating window in the manner of a layer style dialog. At one side every processor there is, with a box to tick: colour, levels, blur, motion blur, sharpen, glow, chroma key, luma key, vignette, duotone, pixelate, grain, RGB split, mirror, invert; and, for a layer with a picture, its source's **curves, hue and levels** (see Grading below). Those in use come first, in the order the picture goes through them: drag to reorder, **+** duplicates one, the bin removes it, unticking keeps its settings. At the other side, the settings of the one selected. Up to 8 run in cascade, in 16-bit floating point on the card, each also shown as a row under its layer. At 1080p on the integrated Radeon a picture costs 0.98 ms with none and 8.88 ms with five. Titles drawn by the canvas don't take them yet. The model is `scene/gr_proc`.
- **Clipping:** **Clip to below** makes a layer show only inside the one under it, following its real shape and its gradient's transparency; a group can clip its content to its frame.
- **Groups with parameters:** a group holds named values, and any property inside can be bound to an expression of them: directly (`{size}`), as a choice (`{team | home: #E33, else: #888}` or `c ? a : b`), or as a repeat count (**Repeat** `{n}`, each copy offset, `{i}` its number). Tasks set them live (`set Scene/Group param.name value`).
- **Properties for each element:** sections for the layer, shape, fill, stroke, text, effects, parameters and bound properties. A gradient bar shows the blend as drawn: click to add a stop, drag to move it, drag off to remove. The colour picker has a saturation/brightness square, hue and opacity strips, typed values and recent colours. A property's name, clicked, binds it to an expression.

The arithmetic (arranging, picking, aligning, colours, gradients) is `scene/gr_arrange` and `scene/gr_paint`, checked by `build\gr_scenetest.exe`. A scene of 620 elements (1 000 items once its groups repeat), with gradients, strokes, shadows and glows, draws in the composer in 4.2 ms of CPU a frame on average (6.8 ms at worst) while a layer is dragged; 116 MB in all.

Screens, windows, cameras, videos and images show their real picture in the scene. The sound is mixed apart: see [Mixer](#mixer).

## Timeline

**Window › Timeline** (Ctrl+Shift+T), at the bottom by default, beside the Scene Composer. It is where things move: a title that slides in, a camera that grows, a fade. Each **task** is one of those, prepared beforehand and run live with a key, a pedal, a click or another task. It holds **points** (a layer's property having a value at a moment, and moving from one to the next) and **steps** (cut, show, fade, set a text, run another task).

To make something move: with the composer in **Preparation**, click the ruler at 0 s and put the layer where it starts; click the ruler where it should end and move the layer there; **Play**.

- **The list** of tasks on the left (when there is width; otherwise a task menu in the bar), under the scene each is for, each with its length, its steps and a play button to run it on the spot. **+** makes an empty one for the scene in the composer. Double-click or F2 renames, Delete removes, Ctrl+C, Ctrl+V and Ctrl+D copy, paste and duplicate, dragging reorders; the right button has it all.
- **Its scene:** the button under the bar says which scene the task is for and changes it (so do dragging it under another scene's heading, its menu and Properties). Moved to another scene, what it did to the layers of the first it does to those of the same name in the new one. **Any scene** ties it to none. When the composer is on another scene, **Open** goes to the right one.
- **The timeline:** one lane per thing the task acts on (the scenes, a layer's visibility, a layer's opacity, a sound's gain, a title's field, other tasks), coloured by kind, under a time ruler. A step at a moment is a marker with what it does beside it; a **move** (any number set over a duration: opacity, position, size, gain…) is a bar over its duration with its curve drawn inside.
- **Animating:** clicking a moment of the timeline shows the scene as it is then, and from there every change to a layer in the composer (moved, sized, faded, an effect turned up) becomes a point at that moment, and one at the start with what it was. Both windows say so in red. **Done** (Esc) puts every layer back and keeps the points. A scene that is live is never posed: the strip says to use Preparation. Going to another scene, from one mode to the other, or running it live, ends it; and while a task runs live, clicking its timeline doesn't stop it.
- **Points** are diamonds on a lane per property, with the way the value goes drawn between them. Drag one in time, double-click a lane for a new one, click to edit its value and its curve to the next (linear, ease, in, out, hold, over, bounce). 200 properties moving at once over 1 000 layers cost 0.32 ms a tick.
- **Signal:** what runs the task by itself. A window asks for a key, a combination or a button of any device Windows sees (pedals, pads, gamepads, media keys) or of MIDI; or it is a scene going on air. Signals work while the composer is in **Live**. Keys count in Greedy's windows, never while a text is being written; devices count always.
- **Loop** starts the task again at its end, until it is stopped.
- **Add** puts a point for the selected layer, or a step, at the cursor (the violet line; click or drag the ruler to place it): a cut or a transition to the next scene, the scene to go next or straight live, a layer shown, hidden, **faded in or out**, its sound **faded in or out**, muted or unmuted, a title's text, another task, or **any property**, at once or over a duration.
- **Editing:** drag a step to move it in time, a move's right end to change its duration; they stick to the cursor, to the other steps' starts and ends and to the ruler's ticks (Alt: free). The selected step's moment, duration, curve (linear, ease, in, out, hold) and value are edited under the timeline; ← → move it 100 ms (Shift: a second), Ctrl+D copies it to the cursor, Delete removes it. Ctrl+wheel zooms, Shift+wheel scrolls in time, **↔** fits the whole task.
- **Play** (Space) shows the points moving in the scene being prepared; nobody else sees it. With the live scene on the stage the button reads **Run live**, and it is for real: it plays with a red playhead: steps fire at their moment and moves are interpolated every tick (1 000 eased moves cost 0.28 ms per 60 Hz tick). **Parameters** (`$team`, or `$1`, `$2`…) are given each time it runs, and relative values (`+=1`, `-=0.1`) count from where things are, so a *Goal* task can add to the score.
- **What is gone:** a lane whose layer was removed or renamed says so in amber, with a bin for all it has; a property whose points all have one value says it doesn't change.
- **Record what I do** (in the bar's menu) makes a task from what the operator does next (switching, showing and hiding, moving, editing any property), each step at the moment it was done, counted from the first.
- The timeline's model is `scene/gr_taskedit` (lanes, points, summaries, retiming with re-sorting) and `scene/gr_animate` (animating by doing), on top of the timed steps, tracks and moves in `scene/gr_scene`; all are tested in `gr_scenetest`. Devices are heard by `engine/gr_signals`.

### Ids and classes

**Window › IDs & Classes** (Ctrl+Shift+L). An **id** is one thing's own handle (`#score`), a **class** one that several share (`.sponsor`): any layer, source or scene can have them, here or in Properties. A task that acts on `#score` finds it wherever it is and whatever it is called; one that acts on `.sponsor` acts on all of them. The window lists every one, who carries it and how many tasks use it: tick a class to give it to what is selected, double-click to rename it everywhere (in the tasks too), the bin takes it off everything. The model is `scene/gr_names`.

## Preview
**Window › Preview** (Ctrl+Shift+P), in the center by default. A double click on a resource in the browsers sends it there, or dragging onto it a device, a file, a scene or a layer, and the Preview comes to the front:

| Source | What it shows |
|---|---|
| Screen | Live, as the screen changes (desktop duplication, on a capture thread and device of its own, on the card that drives that screen). When that card also draws Greedy, frames go from capture to view without leaving the card: a shared texture handed over with a keyed mutex, never through memory. A frame the view hasn't taken yet is skipped, never queued |
| Window | Live, with Windows.Graphics.Capture: what the window draws, even covered or partly off screen, on the card that draws Greedy and handed over the same way. Says so when it is minimized or closed |
| Camera | Media Foundation, its largest mode at its highest rate, decoded and converted on the card when it can (otherwise in memory, uploaded by the capture thread, never by the window). Says so when another program has it or privacy settings forbid it |
| Video file | The picture only, at its own pace and looping, decoded on the card (a 1080p H.264 recording decodes at 425 fps there, 67 fps in memory). A transport under it: play and pause (Space), a frame on or back (← →, with Shift ten), a timeline to click or scrub (the picture holds still while scrubbing, and plays on after if it was playing), Home and End; the timecode (hh:mm:ss:ff), the frame number and the rate. A seek lands on the exact frame: decoded from the key frame before it, shown only when it gets there |
| Audio input, output, loopback, program | A live **waveform**, channel by channel: lowest to highest with the RMS inside, clipping in red, peak and RMS of the last 300 ms in dBFS beside each lane, a time ruler. The wheel zooms time (from 2 ms, where single samples are joined into a trace, to the whole history), Shift+wheel zooms amplitude, dragging freezes the view and looks back, a double click or **Back to live** returns, Space pauses. Everything is opened shared and only read: inputs as the system's level meter does, outputs through their loopback, a program through process loopback. Silence keeps time going. The history (up to 30 s of samples, then summaries of 64 and 4 096 samples for many minutes, 32 MB at most) lives only while it is shown and is never saved |
| Audio file | Any format Windows reads (WAV, MP3, AAC, FLAC, WMA...), decoded on a worker into the same waveform, all of the file: it fills in as it decodes (a 5-minute MP3 in 0.75 s, a 12-minute AAC track in 3.8 s), then shows its exact length. Every sample is kept (up to 192 MB, 17 minutes of stereo at 48 kHz) so any part zooms down to single samples; the ruler counts from the start, peak and RMS are those of what is in view, **Whole file** or a double click shows all of it again, Home and End go to its ends |
| Image file | Any format Windows reads, decoded on a worker and scaled down past 8 192 pixels a side. The worker also builds the mip levels and makes the texture itself, so the window only swaps it in: a 10 000 × 5 000 PNG costs the window a 0.21 ms frame (103 ms when the window uploaded it) |
| Greedy bus | Its wiring, live (experimental, see below) |
| Scene or program | A scene of the production, or the program bank as on air with its transition as it moves |

Every picture (screens, windows, cameras, videos, images) starts fitted whole and centered, shrunk with trilinear filtering from its mip levels. The wheel zooms around the pointer up to 6400 %, dragging moves it, **Fit** and **1:1** (or a double click to fit) sit at the bottom right with the zoom; from 200 % pixels are sharp squares, and from 1200 % a grid shows between them and the one under the pointer is outlined. Under the pointer, at the bottom left: that pixel's position and colour (R, G, B, alpha when not opaque, hex), read back from the card one frame later so the view never waits for it.

**Grading (experimental).** Edited in a layer's **Processors**, under curves, hue and levels; the Preview shows each picture as its source's processing leaves it, with nothing over it. The tools: **Curves**, **Hue**, **Levels**, **Scopes**. The grade belongs to the source in the production (a device or a file gets one the first time something is changed), is saved with it and runs on the card as lookup tables: 0.50 ms for a 1080p frame, 0.59 ms for 4K at fit on an integrated GPU, within 1/255 of the same grade computed in memory. Each tool gets its own area beside the picture, as large as the window allows and kept to its shape:
- **Curves:** luma, red, green and blue, square so the diagonal reads as unchanged; monotone (no overshoot), up to 32 points, the histogram of that channel behind, the other curves in use faint. Click the curve to add a point, drag it, double-click or Delete to remove. **Drag on the picture** to bend the curve at that pixel's value (the pixel's place on the curve shows as you point).
- **Hue:** hue vs hue, hue vs saturation, hue vs luma, on a wheel that wraps around (red at both ends), with the picture's colours as a histogram weighted by how colourful each pixel is. It starts with no points; each moves only the hues near it (a sixth of the wheel at most to each side), and keeps its hue's colour when selected; dragging on the picture works here too.
- **Levels:** input black, gamma and white over the picture's histogram (what is cut is shaded), output black and white, and saturation in the strip (a notch and double-click at 100%). **Pick neutral** balances white: click something that should be grey or white (a grey card, a wall) and gains in linear light make it grey of the same luminance (averaged as light over the pixels around the click, of the picture as it came; a saturated colour or black is refused). The strip reads the balance as stops warmer or cooler and toward magenta or green; a double-click on the button undoes it. A light-blue sky picked went from 124 190 232 to 178 178 179.
- **Scopes:** waveform, RGB parade, vectorscope (75% targets and the skin tone line) and histogram, of the graded picture, as a dark card at the bottom right.
- **Bypass**, **Split** (the original left of a line you drag, the grade right of it) and **Reset** in the strip at the top.

**HDR pictures.** Images whose pixels are light rather than codes (JPEG XR, and OpenEXR or Radiance where Windows has a codec) open in half floats as linear scRGB (1.0 = 80 nits), up to 4 096 pixels a side, with the light they are mastered to measured (the brightest channel's 99.98th percentile, so a few hot pixels don't set it). On an SDR screen they are tone mapped with the EETF of ITU-R BT.2390 on the brightest channel, so hues hold: reference white (203 nits, BT.2408) lands near 75% and highlights roll off into white instead of clipping. They are graded on their **PQ signal** (SMPTE ST 2084), as HDR grading is done: curves and levels act on it, the curves read out in nits, white balance gains act on light, and the scopes show the PQ signal marked in nits (1 to 10 000, reference white stronger, the measured peak in violet). On the card it matches `base/gr_hdr`'s sums within 1/255; a UHD HDR picture costs 4.3 ms graded whole, 1.14 ms graded at 1920 × 1080 (as a fitted Preview shows it), and SDR pictures don't pay for any of it (a separate build of the shader). Not yet: HDR output to HDR screens (both screens here are SDR, so it couldn't be checked), HDR desktops captured in floats, and HDR video (HEVC PQ/HLG).
The grade lives in `scene/gr_grade` (curves and tables), HDR's sums in `base/gr_hdr` and `scene/gr_gradeedit` (every change, kept in bounds), the analysis in `media/gr_colorscope`, the processing in `gfx/gr_gradepass`; `ui/gr_gradeui` only draws and routes input, so any other tool can drive the same grade. The Scene Composer doesn't show it yet: it doesn't draw real pictures.

Nothing is captured or decoded while the Preview isn't on screen (audio files decode once, whole). ASIO drivers are not opened just to look (that would take the device). Still to come: the cursor in screen captures.

**Bus wiring (experimental).** A bus as two maps side by side: programs playing into the bus's outputs, and Greedy's sends (the inputs) reaching every program. The channels are Greedy's, so the wires end there, facing each other in the middle. A wire is as opaque and as thick as the sound in it right now. Channels are grouped as the height allows (256 outputs read as 15 groups of 18 in a 1600 × 920 window), each group as loud as its loudest channel. It reads levels the bus service keeps per program and per channel only while it is shown, apart from the editor's meters. Not editable; it may change or go.

## Sound processing

`src/dsp`, written from scratch, for broadcast and post work: float32, any rate from 8 to 384 kHz, up to 8 channels, blocks of 1 to 4 096 samples. While processing nothing allocates, locks or calls the system; settings change from any thread and glide without clicks. Checked by `build\gr_dsptest.exe` (79 checks, with the variable-ratio converter the mixer uses) with these results:

- **Parametric EQ**, 8 bands: bell, shelves, low and high cut at 12/24/48 dB/oct, notch and band-pass. The bands are designed against the analog prototype, so they keep their shape up to Nyquist: a 16 kHz bell at 48 kHz is 12.000 dB at its centre, and across bells from 1 to 18 kHz the worst error is 0.61 dB, against 5.76 dB for the usual bilinear design. Cuts land exactly at −3.01 dB at their corner.
- **Compressor:** threshold, ratio, soft knee, attack and release, programme-dependent auto release, auto makeup, peak or RMS detection, stereo link, up to 20 ms of look-ahead, and a sidechain with a high-pass so bass doesn't pump it. Its static curve matches theory to 0.00 dB.
- **Gate, expander and ducker:** threshold with hysteresis, range, hold, look-ahead, and a sidechain with high and low cuts. The ducker takes an external key, for example voice over music.
- **True-peak limiter:** look-ahead, held under its ceiling as measured at 4× oversampling (ITU-R BS.1770). The worst case over eight hard test signals is −0.9991 dBTP at a −1 dBTP ceiling.
- **Noise reduction:** spectral, with three ways to know the noise:
  - **learn it** from a few seconds of it;
  - a **preset** when there is no time to record a sample: hiss, room (pink), HVAC, fan, or mains hum at 50 or 60 Hz (a comb that takes each harmonic down by 85 to 131 dB);
  - **adaptive**, following the noise floor as it changes.

  At 12 dB set it takes 10 to 11 dB off white or pink noise and keeps the voice within 0.04 dB. Latency: 10.7 ms.
- **Loudness meters** (EBU R128 / ITU-R BS.1770): momentary, short-term, integrated, loudness range, true peak, peak and RMS. They read EBU Tech 3341 and 3342's test signals within 0.02 LU.
- **The channel strip** (`dsp/gr_strip`) runs them in a console's order: trim → noise reduction → gate → EQ → compressor → limiter. Its latency stays fixed whichever stages are on (12.4 ms at 48 kHz, plus the compressor's look-ahead when one is set), so switching a stage never moves the sound against the picture. With every stage on, 48 kHz stereo costs 1.5% of one core.
- **Switching live is clean.** Turning the strip or a stage on or off crossfades over 10 ms. A stage coming back on first runs for its latency, so nothing it held from before is heard, and it starts at its current settings rather than gliding from old ones. Checked by switching 333 times on a tone: the sound never drops (lowest block −6.02 dBFS for a −6.02 dBFS tone), and no sample moves faster than the sine itself, so nothing clicks. A stage that is off costs nothing.

**Audio Processing** (Window menu, Ctrl+Shift+A) edits the strip of the sound source the Preview listens to. Double-click a microphone, input or sound file in I/O or Media.
- **The settings belong to the source in the production**, as its picture's processing does. They are saved with it, and tasks can set or animate them by name (`fx.comp.threshold`, `fx.eq3.gain`...). Only the settings that differ from a new source's are written.
- **Tabs:**
  - **Noise:** learned, preset (chips for each preset), or adaptive. It draws the noise floor it is working against.
  - **Gate:** gate, expander or ducker. Its transfer curve is drawn with a dot where the sound is now.
  - **EQ:** the response curve over 20 Hz–20 kHz, with a point per band to drag. Across is frequency, up and down is gain, the wheel sets Q. The selected band's own curve shows under the whole.
  - **Compressor:** its curve and the same live dot.
  - **Limiter.**
- **Every value** is a row with a track: drag it (Shift for finer), use the wheel, or double-click to go back to a new source's setting. Every control has a tooltip saying what it does and the usual values (−23 LUFS for EBU R128, −1 dBTP for delivery...).
- **The meter column:** trim, peak before and after, what each stage takes away now, and EBU R128 loudness after the strip (momentary, short-term, integrated, highest true peak).
- **When narrow**, the meters move under the controls; tabs that don't fit go into a menu.
- **The measuring** (`media/gr_fxmon`, outside the window) runs the source's strip on what the Preview has received. A check with a −6 dBFS tone and +12 dB of trim reads −6.02 dBFS and −6.01 LUFS in, and −1.00 dBTP out with 6.98 dB of limiting.

What the window changes is heard through the [Mixer](#mixer).

## Mixer

Every sound source of the production (microphones, inputs, what an output or an app plays, and sound files) gets a channel, and each channel runs through its own strip from Audio Processing. Window menu, Ctrl+Shift+X.

**The engine** (`engine/gr_mixer`, no UI, checked by `build\gr_mixtest.exe`, 34 checks):
- **Each card on its own clock.** A source's card never runs at exactly the output's rate. The mixer measures each one's real rate from the timestamps of what it delivers, over up to 16 s, and resamples it by that much with a variable-ratio converter (`dsp/gr_asrc`, 1 024 phases), plus a gentle pull that keeps its queue at its target. Measured over 120 s, simulated cards:

  | Card | Steered to | Faults after start | THD+N |
  |---|---|---|---|
  | 48 kHz, +200 ppm, bursts of 480 | +200 ppm | 0 | −105.1 dB |
  | 48 kHz, −300 ppm, bursts of 441 | −300 ppm | 0 | −104.8 dB |
  | 44.1 kHz, +150 ppm | +150 ppm | 0 | −106.5 dB |
  | 96 kHz, −1 000 ppm | −1 000 ppm | 0 | −111.8 dB |

- **Per channel:** strip → alignment → fader, pan and mute. Every channel is delayed to the slowest strip's latency, so sounds that meet stay in line (two copies of one sine sum to exactly −3.010 dB). Mono pans at constant power, stereo balances, and 5.1 or 7.1 fold down to stereo at ITU levels. Every change glides over its block: a fader thrown and then muted moves no sample faster than the sine itself.
- **Audio follows video.** A channel is heard as much as its source shows in the programme scene, faded with the transitions. A sound file that comes on air starts from the top. Turn it off for a channel that should always be in the mix.
- **Solo** listens before the fader on the monitor; the programme goes on as it is.
- **Master:** programme fader, a true-peak safety limiter (−1.00 dBTP while taking 8.9 dB in the test) and EBU R128 loudness.
- **A card that disappears** leaves silence, and the channel comes back by itself when it returns.
- **Cost:** 64 stereo channels, a third at 44.1 kHz, take 8.2% of each block's time with nothing on and 22.7% with every strip stage on, shared among the cores. The window shows the delay from input to output: 15 ms in the app with no strip stage on.

**Devices** (`engine/gr_mixio`, checked by `build\gr_mixiotest.exe`, 16 checks): the programme goes to one output, event-driven, and that output's clock drives the mixer. With no output chosen it keeps time on its own (2.000 s of sound made in 2.008 s). The monitor can be any other output, on its own clock. Inputs are captured with their timestamps; files are decoded and played from memory (a 44.1 kHz test file plays at its own level and speed).

**The window:**
- **A strip per channel:** name and state (time for files), pan, M(ute), S(olo), AFV, FX (opens its Audio Processing), ▶ for files, meters and fader. A tally on top shows when it is on air.
- **Each channel** is renamed with a double click on its name (F2), and its menu (the right button) mutes, solos, resets or removes it; a source that is on air can't be removed.
- **The master:** programme out and monitor out, monitor level and DIM, programme meters with the limiter's reduction, programme fader, momentary, short-term and integrated loudness and true peak (click I to reset), the limiter's ceiling, and what the mixer costs.
- **In a short dock** the buttons stack beside the fader and the master sits beside the strips; when there is height, the master stacks and the faders get a scale. Strips that don't fit scroll sideways.
- **Saved with the production:** each source's fader, pan, mute and AFV (`mix.fader`...), which tasks can set like any property. The outputs and monitor level are the machine's settings.
- It is redrawn only while something moves.

Not yet: the sound of video files, and capture through Greedy's ASIO buses. Heard output was not checked in tests, which never open a real output; choose one in the Mixer's Programme out to listen.


## The core
Everything below the interface is a set of services with no interface of their own; panels only show them. A panel can be closed, crash or be rewritten without the service behind it noticing.

| Service | What it does |
|---|---|
| Resources | One registry of everything Greedy can open: devices, loopbacks, screens, windows, cameras, ASIO drivers, Greedy's buses. Who holds what, shared or exclusive |
| Master clock | One timeline in nanoseconds for every medium; it can be steered by a device's clock. Sample and frame conversions, SMPTE timecode |
| Scheduler | A worker pool with priorities, sized to the performance cores |
| Events | Topics any thread can post to; views subscribe and are woken on the window's thread |
| Incidents | A structured log (`bin\incidents.jsonl`) written by its own thread, never blocking the caller. `greedy.log` is written the same way |
| Files | Productions and settings are saved by a writer thread (a temporary file, then a replace): a slow or synced disk never holds the interface. Whether a source's file is there is asked on another thread too, and the answer arrives as an event |
| Fault isolation | Each part is a component: a crash in one leaves a dump and an incident, and stops only that part |
| Latency compensation | When every signal of a live graph arrives and how long each must wait so that what meets lines up, adding no more delay than the meeting needs. Policies as for the buses (coordinated, fast: never waits nor makes others wait, delayed by a set time) and sync groups (a scene's picture and sound delivered together). One pass, linear: 0.04 ms for 1 000 nodes, 0.8 ms for 10 000, 27 ms for 100 000 (`build\gr_latbench.exe`, which also checks a production worked by hand) |
| Budgets | Deadlines per task (a frame, a pass), with misses counted and reported |
| Selection | What the operator has selected, one thing Greedy-wide; browsers and the composer set it, Properties shows it, a change is an event |
| Production | Sources, scenes, layers, banks, tasks: every property by name and type, so tasks, Properties and files share one table. Found by id or name through an index: flattening a 1 000-layer scene three scenes deep for drawing takes 32 µs, its latency 0.035 ms; 1 000 tasks waking together advance in 0.11 ms; a 3.8 MB production (33 000 layers) saves in 36 ms and loads in 43 ms (`build\gr_scenetest.exe`, which also runs 331 checks: a studio, design elements, live and preparation, arranging, paints) |
| Settings | Per workspace (`-workspace <name>`): each position (playout, ingest...) keeps its own panels and choices |

## I/O Browser

**Window › I/O Browser** (Ctrl+Shift+I). Everything the machine can take in or give out, found in real time (a device plugged in, a window opened or renamed, an app that starts playing shows up in tens of milliseconds):

| Tab | Sections |
|---|---|
| ASIO | Greedy's buses (made here, edited in Properties) and every ASIO driver installed, 64- and 32-bit |
| Audio | Inputs, outputs, system loopbacks (what each output plays) and app loopbacks (what each application plays), with background apps (tray apps, helpers: no window on the taskbar) apart from open ones |
| Video | Screens, windows, cameras |

Sections fold, a search field filters every list, and the system's defaults are marked.

## Media Browser

**Window › Media Browser** (Ctrl+Shift+E). Files, as in a code editor's explorer, with filters by type (video, audio, image, subtitles, projects), by extension and by size.

- **Built for big folders.** 40 000 files in one folder scroll at 0.17 ms of CPU per frame. Rows are virtual: only what is on screen is laid out.
- **Results stream in.** A folder shows its first entries in about a millisecond and the rest arrive in sorted pieces while it is read; nothing waits for the whole folder.
- **Filters search whole trees.** With a filter on, the folders below are read in the background and every folder shows how many matching files it holds; folders (and places) with none are hidden. 80 000 files in 1 111 folders are read in about 110 ms.
- **Live.** One watch per tree follows every change below it: a matching file created three levels down is counted in under a millisecond.

## ASIO buses

Each Greedy bus is an ASIO driver of its own ("Greedy Bus 1", "Greedy Bus 2"...): any ASIO program can open it, and what it plays reaches Greedy, and what Greedy sends reaches it.

| | Greedy | RATA |
|---|---|---|
| Buses | 1 024 | 256 |
| Channels each way | 1 to 1 024 | — |
| Programs on one bus | 64 at once, or exclusive to one | 16 |
| Which programs | All, all but a list, or only a list | All |
| Samples | 32-bit integer, 32-bit float, 24-bit | same |
| Buffer | The program's choice (16 to 4 096) or fixed | same |
| Rate | Programs at any rate, converted, or the bus's only | same |
| Timing | Coordinated, fastest, or deliberately delayed | — |

- **One clock.** A bus's sample clock is derived from Greedy's master clock, so buses never drift from each other or from video. A program at another rate is converted exactly (rational polyphase, 109 to 154 dB signal to error, aliasing below -96 dB).
- **Every latency is known.** Each driver publishes, in bus samples, when its program hears what Greedy sent and when Greedy hears what it played. The round trip measured on a bus is exactly the sum of the two (800 samples measured against 400 + 400 announced), which is what lets Greedy line up every medium.
- **Coordinated, fastest or delayed.** Lining things up is a choice per bus: coordinated (its margins follow the coordinator), fastest (smallest margins, left out of the compensation), or held back on purpose by a set time. The program's audio thread priority is set per bus too.
- **Live changes.** Settings apply at once; a program is asked to reset only when it has to reopen (channels, format, buffer, rate, access).
- **Before Greedy starts.** Settings are kept in the registry, so a program can open a bus while Greedy isn't running (it gets silence and its own clock until Greedy comes up). The control panel button in any program opens Greedy on that bus.
- **By the right button** in the I/O Browser a device is previewed or added to the scene, and a bus removed (Delete too; it asks first).
- **Edited in Properties.** Select a bus and Properties shows its whole editor, section by section:
  - channels, access, format and timing;
  - **what the timing makes**: each margin, any deliberate hold, and the round trip at the bus's buffer (two buffers plus both margins, the same figure the bench measures);
  - the programs on the bus with their rate, buffer, latencies and dropouts, a meter each;
  - a meter for every channel;
  - **the transport's health**, refreshed every second: the service's work per pass, the share of its passes that came late, and its worst gap against the margins, flagged when the margins no longer hold it.
- **Listing a bus as an ASIO driver** needs an administrator once per change: Greedy asks Windows with one prompt and does that one step elevated. 64- and 32-bit drivers are built and listed together.

**How the signal travels.** Rings between Greedy and programs are laid out in blocks of 64 samples with every channel side by side, so a pass over all channels is one sequential sweep of memory. Each ring also carries the **peak of every channel's run of every block**, written by whoever writes the ring as it copies (the data is in its cache then). A zero peak is silence, so silence is neither written nor read: meters take one number per 64 samples, and the mix skips silent channels outright. With hundreds of channels, most are silent at any moment, so the cost follows what sounds, not what is open. The send is written straight into the ring for channels that are sounding and through a small cached scratch for the rest, so a channel that starts to sound costs one copy and a silent one costs nothing. Sample conversions (32-bit integer both ways) and the copies, sums and peaks are SSE2. Settings are written to the registry outside the lock the service takes every millisecond, so editing a bus never stalls it.

**Measured** with `build\gr_busbench.exe`. It runs the bus service and the real driver DLL end to end, with fake programs that play their inputs back and no audio device anywhere; CPU is counted in cycles per thread. These runs were on a Ryzen 7 4800H that was in use at the same time, so the figures move by a few points from run to run. Every case below had no dropouts:

| Bus | Before | Now |
|---|---|---|
| 1 024 × 1 024, buffer 128, meters only | 28.7% of a core (service pass 66 µs) | 10 to 12% (service pass 5 µs, 1.3% of a core) |
| 1 024 × 1 024, mixed, 32 channels sounding | — | 13 to 15% |
| 1 024 × 1 024, mixed, every channel sounding | 38% | 34 to 39% (one copy each way: as low as shared memory goes) |
| 8 programs × 64 channels | 36% | 9 to 20% |

The fastest timing with 2 channels and a 32-sample buffer gives a 4.33 ms round trip. Programs at 44.1 and 96 kHz on a 48 kHz bus are converted on the fly, and every sample format was checked.

The bench also counts the service's passes that come half a millisecond late or worse. On this laptop that was 1 to 4% of them, with gaps up to 2.7 ms whatever was tried: the system's own interrupts. The fixed margins cover it today. Making margins follow the lateness actually measured belongs to latency compensation, which comes next.

## Performance Monitor

**Window › Performance Monitor** (Ctrl+Shift+M). For sessions that push the machine, it shows how hard each part works and how much of that is Greedy, with two minutes of history:

Sections share the width in columns of a readable size (Processor, Memory and Graphics side by side on a wide panel, one column on a narrow one), since graphs and the processors' columns only get harder to read when stretched. Every section reads the same way: the measure large, its scale small after it, **Greedy's share** at the right, and below it a graph where **Greedy's part is solid** and the rest of the system the same violet seen through. At a glance you see how busy the machine is, how much of that is Greedy, and, on the processor, how evenly the load spreads over every logical processor.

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
- **The window's thread never waits.** Each window (the main one and every floating panel) is told by a message when it may draw, so it keeps drawing inside Windows' own loops (moving, sizing, menus, dialogs). Presents never block: a card that is still busy gets the frame when it catches up, and no window sends more than two frames of work ahead of the card, however busy another program keeps it.
- **Nothing waits forever for a lost message.** A full message queue (another program flooding Greedy) can refuse a post; a watchdog four times a second finds any window that has waited too long and starts its frame over, and events left in their queue are dispatched. Messages sent from other threads, which Windows hands over before anything posted, can't hold frames back either: overdue windows draw from inside such a flood.
- **Stalls are caught where they happen.** A thread of its own asks the window's thread a question every quarter of a second; no answer within a second writes where the thread is (its call stack) to the log and the incidents.
- **Big productions stay cheap to show.** Views draw a scene's topmost 3 000 items at most and say so when they simplify; nested scenes too small or faint to be seen are never flattened; the stage's latency line is worked out again only when the production changes.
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

**Trying to break it.** The stress harness drives Greedy in the background on the second screen, under every other window and never focused. It runs with ten floating panels, the Preview showing the screen it sits on (it captures itself), another heavy program keeping the integrated card about 75% busy, and three productions made to hurt:
- 300 scenes nested in one chain, so the programme flattens 12 000 layers, plus 500 tasks of 50 steps;
- 40 scenes where each nests the next three (262 144 items, all visible);
- one scene of 30 000 layers, plus 3 000 tasks of 100 steps (52 MB).

Throughout, another thread sends the window's thread a message every 2 ms and times the answer:

| Step | Slowest answer |
|---|---|
| A panel dragged 600 steps | 1.2 to 2.8 ms |
| Ten panels dragged together, one thread | 3.5 to 4.6 ms |
| Ten panels dragged at once from ten threads | 5.7 to 10.8 ms |
| Every panel resized 60 times | 8.3 to 14.2 ms |
| The main window resized 60 times | 9.1 to 11.1 ms |
| 35 000 mouse moves posted (the queue overflows) | 5.0 to 5.8 ms |
| 5 000 wheel notches posted | 5.1 to 7.1 ms |

No answer took more than 16 ms in any run, nothing timed out, and no window waited for a frame except in the first second, while the ten panels are created. ``GREEDY_FRAMESTATS=1`` writes the figures behind this to the log, one line per window per second.

## Layout

```
src/
  base/   containers, clocks, log, incidents, faults, events, resources, budgets, settings, worker pool
  hw/     hardware detection and live performance sampling
  gfx/    device, swap chain, canvas, atlas, shaders, text, SVG, the grade pass
  io/     live device, loopback, screen, window and camera detection
  media/  the file tree behind the Media Browser, the Preview's sources (screens, windows, cameras, video, image and audio files, audio and its waveform history), colour analysis and scopes, the sound processing's monitor
  asio/   Greedy's buses: the driver DLL, the bus service, the sample-rate converter
  engine/ the latency solver, the mixer and its devices
  dsp/    sound processing: variable-ratio converter, EQ, compressor, gate/expander/ducker, true-peak limiter, noise reduction, loudness meters, the channel strip
  scene/  the production (sources, scenes, layers, banks, tasks, its file), the studio that runs it, the sound service that feeds the mixer, grades and their editing, layouts, timeline editing, animating, ids and classes, processing layers
  ui/     theme, icons, widgets, tooltips, popups, title bar, menus, docked panels, status bar, the browsers', Preview's, Properties', Scene Composer's, Timeline's, IDs & Classes', Processors', Audio Processing's, Mixer's and monitor's views, scenes drawn, the bus wiring
  app/    start-up, the frameless window, floating panel windows, the loop, frame pacing, the watchdog and the stall detector, frame statistics
res/      manifest and resources
tools/    gr_mkicon: builds greedy.ico from the logo with the app's own rasteriser; benches and checks (buses, latency, productions, sound processing, mixer, mixer devices)
assets/   logo and screenshot
```

## Building

Needs [w64devkit](https://github.com/skeeto/w64devkit) (GCC and windres) on `PATH`, or its `bin` folder in `GREEDY_TOOLCHAIN`.

```
build.bat
```

The result is `bin\greedy.exe`, the latency bench `build\gr_latbench.exe`, the production checks `build\gr_scenetest.exe`, the grade pass against memory and its timings `build\gr_gradetest.exe`, the buses' bench `build\gr_busbench.exe` (`gr_busbench [in] [out] [buffer] [programs] [seconds] [timing] [mix] [rate] [sounding] [programs' rate] [format]`) and the bus drivers `bin\GreedyAsio64.dll` and `bin\GreedyAsio32.dll` (the 32-bit one needs w64devkit's `i686-w64-mingw32-gcc`). It targets x86-64-v2 (SSE4.2, POPCNT), which Windows 11 24H2 itself already requires.

## License

[MIT](LICENSE)
