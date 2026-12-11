# Greedy's limits

Every fixed limit in Greedy, why it is there, and what raising it takes. There are three kinds:

- **Architecture**: part of a format or a layout others share. Raising it is a new version of that format.
- **Budget**: chosen so that the worst case still meets a deadline or fits in memory. Raising it is editing one
  number, after measuring that the worst case still fits.
- **Guard**: far above any real use; it only stops a mistake (a loop, a damaged file) from burying the interface.

When a limit is reached, Greedy says so (an input that fails with "The mixer is full", a task refused with its
reason) or leaves out the least visible part; it never stalls.

## Sound

| Limit | Value | Kind | Why, and what raising it takes |
|---|---|---|---|
| Mixer channels (`GR_MIX_MAX`) | 1,024 | Budget | The table is an array of pointers, so a free slot costs 8 bytes. What bounds it is the block's deadline, shared out among up to 8 worker threads. `gr_mixtest` measures it. |
| Mixing block (`GR_MIX_BLOCK`) | 512 frames | Budget | The most mixed in one go; longer device blocks are cut into pieces. A longer block would keep solos, faders and transitions waiting longer (512 frames = 10.7 ms at 48 kHz) and make the buffers outgrow the second-level cache. It doesn't limit the device's buffer. |
| Worker threads (`CREW_MAX`) | 8 | Budget | Beyond that, handing out the work costs more than it saves at this block length. |
| Channels of one source (`GR_DSP_MAX_CH`) | 8 | Budget | 7.1, the widest layout of WAVE. A bus or a card with more gives its first 8: wider ones belong to routing, not to one strip. |
| Look-ahead lined up (`ALIGN_MAX`) | 4,096 frames | Budget | 85 ms; the longest processor looks ahead 20 ms. |
| Clock steering (`STEER_MAX`) | 3,000 ppm | Guard | A sound card is within 100 ppm of its rate; past this something else is wrong and it must not be hidden. |
| Seconds of a file held in memory | 10 | Budget | So a cue starts at once; the rest streams from disk through a 5.5 s ring. A file can be any length. |
| ASIO buses (`GR_BUS_MAX`) | 1,024 | Budget | The driver's identifier has room for 65,536. |
| Channels of a bus, each way (`GR_BUS_CH_MAX`) | 1,024 | Architecture | Names and meters sit in the section drivers share with Greedy: changing it is a new `GR_BUS_VERSION`. |
| Programs on a bus (`GR_BUS_CLIENTS`) | 64 | Architecture | The same: a slot for each in the shared section. |
| A bus's ring (`GR_BUS_RING`) | 16,384 frames | Architecture | The same; 341 ms, four times the longest ASIO buffer. |

## Scenes

| Limit | Value | Kind | Why, and what raising it takes |
|---|---|---|---|
| Scenes, layers, sources, tasks | none | | Memory. `gr_scenetest` runs 2,003 sources, 504 scenes and 33,003 layers. |
| Scenes inside scenes | none | | A scene can't come to show itself, at any depth; that is checked on every change, and is linear in the production's size. |
| Items of one scene, flattened (`FLATTEN_MAX`) | 262,144 | Guard | A scene shown many times inside scenes shown many times multiplies. Past it the rest is left out, never the frame. |
| Items a view draws (`GR_SCENE_DRAW_MAX`) | 3,000 | Budget | What the interface's thread draws in a frame; the topmost ones, so what is missing is what is most covered. |
| Names a view writes (`GR_SCENE_LABEL_MAX`) | 160 | Budget | Text costs more than shapes, and more names than this can't be read anyway. |
| Groups drawn apart, one in another (`MAXD`) | 12 | Budget | Only groups that need a picture of their own (opacity, blending, a clip): each is a texture of the canvas's size. Deeper ones are drawn without it. |
| Pictures captured at once (`GR_PICTURES_MAX`) | 48 | Budget | Each is a thread, a texture and, for a video, a decoder; at 1080p60, 48 of them already move 24 GB/s. Only what some view shows counts, not what the production holds: the rest shows its name. |
| Side of a picture (`MAX_SIDE`) | 8,192 | Budget | 256 MB at 8 bits. The card's own limit is 16,384. |
| Effects of a layer | 4 of each place | Architecture | Part of the production's file. |

## Tasks

| Limit | Value | Kind | Why, and what raising it takes |
|---|---|---|---|
| Tasks running at once (`RUNS_MAX`) | 4,096 | Guard | One that starts more is refused, with the reason. |
| Tasks run by tasks, in depth | 8 | Guard | Enough to compose; past it, it is almost always a loop (a task that comes to run itself is refused apart). |

## Core

| Limit | Value | Kind | Why, and what raising it takes |
|---|---|---|---|
| Events handed out in one go (`DISPATCH_MAX`) | 4,096 | Budget | The rest wait for the next turn, so input and drawing get theirs. |
| Components (`MAX_COMPS`) | 1,024 | Guard | Kinds of things, not instances. The table never moves, so states are read without a lock. |
| Items of the file tree (`CRAWL_LIMIT`) | 3,000,000 | Budget | Past it folders are read as they are opened instead of ahead. |
