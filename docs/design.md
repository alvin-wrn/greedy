# Scene modes and design tools: the design

What this adds to Greedy, how it is built, and in what order. Kept in step with the code.

## 1. Live and preparation

A scene can be edited in two ways:

- **Live.** Edits change the scene itself. If it is on air, they are seen at once.
- **Preparation.** Edits go to the scene's draft, a private copy that is never on air. **Send to live** puts the draft's content into the scene in one change, between two frames. **Discard** makes the draft a copy of the scene again.

The mode belongs to the studio: `gr_studio_mode()`. The Scene Composer and the Preview share it, so the Preview shows the scene as the Composer edits it.

**Model** (`scene/gr_scene`)
- A draft is a scene whose `draft_of` names the scene it prepares. Drafts are saved with the production.
- Drafts never appear where scenes are chosen: lists, banks, nesting, finding by name, latency, the sound service.
- Each draft layer remembers the live layer it came from (`origin`). On send, the live layers take the draft's content and keep their own ids where they have them. Tasks, the selection and running moves keep finding them, and the draft is left as it is.
- Nesting checks look through a draft to its scene: a draft can never send a loop to air.

API:
- `gr_scene_draft(P, id, make)`: the draft, made as a copy if asked.
- `gr_scene_send(P, id)`
- `gr_scene_discard(P, id)`
- `gr_scene_pending(P, id)`: whether the draft differs from the scene.

## 2. Elements

A layer has a **kind**:
- `source`: what layers were until now (a camera, a file, a title, another scene);
- `rect`, `ellipse`, `polygon`, `star`;
- `path`: points with Bézier handles, kept as 0..1 of the box so resizing reshapes it;
- `text`;
- `group`: a container.

**Tree**
- `parent` names the group a layer is in (0: the scene).
- Siblings paint in the order they have in the scene's layer list, bottom to top. A group paints its children where it stands.
- Children are placed in the group's own space: moving, rotating or repeating the group carries them.
- A group has a frame (its box). It can show a fill and a stroke, and clip its content to the frame.

**Paint** (fill, and the stroke's paint)
- Kinds: none, solid, linear, radial, angular, diamond.
- Up to 8 colour stops, plus an angle, a centre and a scale.
- Every part is a property by name (`fill.stop3.color`), so tasks can set and animate it.

**Stroke**
- Width; placed inside, centred or outside.
- Joins: miter (with its limit), round, bevel. Caps: butt, round, square.
- Dash and gap.

**Shape**
- `radius.tl` … `radius.bl` (rect);
- `sides` (polygon, star points);
- `inner` (star's inner radius).

**Text**
- The text itself (any length).
- Font family, size, weight, italic.
- Alignment (left, centre, right), vertical alignment, line height, letter spacing, upper case.
- Fit: as it is, or shrink to the box.
- It is filled and stroked like any shape: gradients, strokes and effects all apply.

**Effects**, as layer styles:
- drop shadow, inner shadow, outer glow, inner glow, each with colour, opacity, blend, angle, distance, size and spread;
- layer blur.

**Blend modes**:
- normal, add, multiply, screen, overlay, soft light, hard light, darken, lighten;
- colour dodge, colour burn, difference, exclusion;
- hue, saturation, colour, luminosity;
- luma and chroma keys for sources.

**Clipping masks** (Photoshop's): a layer marked `clipped` shows only where the nearest unclipped sibling below it (its base) has coverage. That follows the base's actual shape and alpha, gradients included. The clipped layers and their base blend together onto what is below with the base's opacity and blend.

## 3. Parameters

Groups and scenes declare **parameters**: a name and a value.
- A layer that shows a scene can give values for that scene's parameters. One lower third, used in many places, can show a different name in each.
- Tasks set a parameter like any property: `set Scene/Group param.name Ana`.

Any property of any element can be **bound** to an expression instead of holding a fixed value:

| Use | Example |
|---|---|
| Directly | text `{name}`, text `Goal for {team}!` |
| Arithmetic | x `{i * 120}`, opacity `{score / 10}` |
| Conditional (an option mapped to a value) | fill.color `{team \| home: #E33, away: #36F, else: #888}` |
| Comparison | visible `{minute >= 45}`, colour `{score > 2 ? #F00 : #FFF}` |
| Functions | `upper(name)`, `round(x)`, `min`, `max`, `len`, `pad(n, 2)` |

**Loops.**
- A group's `repeat` (a number, or bound to a parameter) draws its content that many times. Each copy is moved by `repeat.dx`, `repeat.dy`.
- Inside the group, `{i}` is the copy's number and `{n}` the count. A table with a row per team is one row designed once.

**Lookup.**
- A name is looked up from the innermost group outwards.
- At a nested scene, the values the nesting layer gives come first, then that scene's own parameters, then the outer scene's.
- `{i}` and `{n}` come from the innermost repeat.

Expressions are evaluated when the scene is flattened, on a copy of the layer. The stored value is never overwritten, so removing a binding gives the layer's own value back. Evaluation is bounded: no loops in the language, at most 1 000 repeats per group, and the flattening limit on items.

## 4. The raw chain

Every effect works from the raw output of the stage before it, never from something already processed:
- Shadows and glows are computed from the layer's own coverage, not from each other's results.
- Clipped layers take the base's raw coverage.
- A group's effects take the group's composed content.

Everything is composed in 16-bit floating point at the output's own resolution. No stage rounds, scales or converts what the next one receives. The only conversion, to the screen's 8 bits, is the very last step.

Colours blend in the picture's own encoding, as design tools do, so what is designed in Greedy looks the way designers expect.

## 5. Rendering (`gfx/gr_design`)

A scene's flattened list is a stream of items with group and clip markers. It is drawn on the card into a 16-bit floating-point target:
- **Rectangles and ellipses**: exact distance fields in the pixel shader, the stroke included. Anti-aliasing comes from the derivatives, so rotated and scaled shapes stay exact.
- **Polygons, stars, paths and text**: rasterised on the processor to exact coverage, by the nonzero rule. Strokes are outlined (joins, caps, dashes), each piece oriented the same way so overlaps add up correctly. Text comes from DirectWrite's glyph outlines. Coverage is cached per element and scale, so it is rasterised again only when the shape changes.
- **Paints**: gradients are evaluated per pixel in the element's own space.
- **Isolation**: groups that need it (opacity, a blend mode, clipping, effects) and clipping sets are drawn into their own targets, then composed.
- **Effects**: separable Gaussian blurs of the coverage, reduced in size for large radii.
- **Blend modes**: normal is done by the card's blending. The rest read what is below in a composing pass over the item's bounds only.
- **Caching**: a scene is drawn again only when the production, the size or the clock changes.

## 6. In the Scene Composer

- **Tools**: select (V), rectangle (R), ellipse (E), polygon, star, pen (P), text (T). Group with Ctrl+G, ungroup with Ctrl+Shift+G.
- **Selection**: several items at once, by Shift+click or a marquee.
- **Alignment and distribution**: relative to the selection, the container, the canvas, or a key object (a reference layer).
- **Layers**:
  - a tree with indentation and folding;
  - an eye to show and hide, a padlock to lock;
  - dragging to reorder and to move into and out of groups;
  - a clipping-mask toggle;
  - a context menu.
- **Properties** shows each section: fill and stroke with a gradient editor, shape, text, effects, parameters, and a binding (ƒx) beside every property.
- **Mode bar**: Live / Preparation, Send to live, Discard. A pending draft is marked.

## 7. Order of work

1. Model: drafts and send; kinds, tree, paint, stroke, effects, text and group properties; parameters and bindings; file; tests.
2. Expressions (`scene/gr_expr`): parser and evaluator, with tests.
3. Flattening: tree, repeats, bindings, clip and group markers, affine transforms; tests.
4. Rasteriser and stroker (`gfx/gr_raster`) and text outlines; tests and a bench.
5. The GPU renderer, then the Composer's stage and the Preview drawing through it.
6. Composer tools, layer tree, alignment, Properties sections, the mode bar.
7. Stress (thousands of elements, effects, repeats), README, commit after each step.
