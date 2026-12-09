# Design an edit with Impeccable

Use Impeccable to decide what the viewer should notice, read, and remember. Use
FreeJ to express that decision in a timed sequence and audition it. The verbs
below are design directions an agent can take. The shell commands use FreeJ's
actual interface. The workflow also works from a plain-language design brief.

| Direction | Decision | FreeJ action |
|---|---|---|
| shape | What is the focal point, for whom, and for how long? | Select the shot, spoken line, cue interval, soundtrack, and delivery formats. Carry the user's wording and any established design direction into the edit. |
| typeset / extract | Which text has the same job wherever it appears? | Put the pinned font, size, measure (`wrap_width`), alignment and padding in a named role. A quote and a speaker ID can share a font with different sizes. |
| layout / adapt | What must stay visible when the composition changes shape? | Anchor titles to safe edges. Override the role's measure by canvas format. Reframe the picture around the subject and inspect its eyes and silhouette. |
| colorize | Which colors carry meaning across shots? | Define named RGBA colors for ink, backdrop and accent. Apply footage grading through an installed effect separately. |
| animate | What moves and what stays still? | Assign a numeric target. Use hold, linear, or ease-in-out keys for an authored change. For sound, bind a named tap and frequency band with explicit limits and attack/release. |
| quieter / bolder | Which element competes with the focal point? | Change one decision first, such as the speaker ID's size or the picture pulse's maximum scale. A request for quieter typography can leave the audio mix intact. |
| critique / polish | Can the viewer still read the longest quote over the busiest shot and follow the subject through the strongest accent? | Compare corresponding frames in both deliveries. Check bounds with `explain`, inspect typography at delivery resolution, and play the interval with sound. Save the selected revision. |

## Share roles across deliveries

Check `freej edit schema sequence --json` for `properties.design` before using
roles. Older binaries accept fully expanded titles with explicit coordinates.
In a version-2 sequence, put styles in `design.roles`, literal `#RRGGBBAA`
values in `design.colors`, and changes for a canvas shape in
`design.formats.portrait`, `.landscape`, or `.square`. A title names its
`role` alongside its own `id`, `text`, `begin`, and `end`.

FreeJ applies the base role, the canvas override for that role, then the cue.
Each property replaces the whole earlier property. Supply all four edges when
overriding `safe`. Use `$ink` to reference a palette entry from `foreground`,
`background`, or `outline.color`. Use the same design object in the two
projects. Keep unique IDs, timings, and actual spoken text on the cues.

An `anchor` names a point on the safe rectangle and its corresponding point on
the padded, rotated, scaled title. Examples are `bottom-left`, `center`, and
`top-right`. Transform x/y are signed pixel offsets from that placement. Omit
the anchor for absolute canvas coordinates. `align` controls lines within the
title. Inspect `painted_bounds`, `safe_overflow_edges`, and `clipped_edges`
at representative frames. Static title bounds describe the authored raster;
for a sound-driven title scale also inspect `audio_scale` and the rendered frame.

## Worked edit: a quote leads and the picture follows bass

For an existing interview, keep the picture, dialogue, title roles and bass
reaction in one sequence. Define Landscape and Portrait as named layouts using
[layout placement](#adapt-a-saved-sequence-to-a-named-box). Inspect the resolved
bounds in `freej edit validate PROJECT --json`, then open
`freej edit play PROJECT --layout Portrait` and press L to switch layouts on
the paused quote. Compare a quiet frame and a bass accent with the
[soundtrack recipe](automation.md#title-and-soundtrack-recipe).

To reproduce the packaged two-project study and its sampled background
measurements, run the example from an extracted runtime:

```sh
python3 examples/interview/design_study.py --freej ./bin/freej --output river-design
```

From a source checkout, use `doc/editor-demo/design_study.py`, point
`--freej` at the built CLI and pass `--font tests/editor/fonts/DejaVuSans.ttf`.
The recipe renders the same nine-second interview at 640×360 and 360×640.
Dialogue remains audible over the music. Only the picture scales with the
pre-mix bass signal. Both text roles stay fixed. The portrait uses a tighter
measure and an explicit source crop around the speaker.

Open the two MKVs and the `*-review.json` reports. Play at each report's
`bass-accent` frame, then compare the three labeled quote stills. The report names the busiest sampled background by measuring horizontal luma changes behind the quote with the text hidden. Check that selection by eye. Check the
longest line, “Every ripple leaves a little room.”, at full delivery size.
Inspect the portion of the image behind the letters as the subject moves.
The output includes the role-based sequence, relative media and font assets,
representative swatches, and technical verification. For another design pass,
save a new variant and compare those same moments.

## Use the same design in a live show

Prefer VectorLayer for live artwork and saved vector cues when the build
supports them. The [drawing guide](drawing.md) covers vector paths,
two-ink printing and frame-by-frame cues.

Include the installed skill's `scripts/design_text.js` using its absolute
path. Launch FreeJ from the generated project directory so project-relative
fonts resolve. The example below belongs in a FreeJ classic script:

```javascript
// Call include("/absolute/path/to/freej-edit/scripts/design_text.js") first.
const project = JSON.parse(read_file("portrait.json", "utf-8"));
const layer = new TextLayer();
add_layer(layer);
layer.start();
const result = applyDesignText(layer, project.design, project.titles[0],
                               get_width(), get_height());
echo(JSON.stringify(result));
run();
```

The helper calls the same native role and palette resolver as the editor.
It sets the live font, size, RGB ink and position using the live glyph
measurements. The caller schedules cues and supplies the intended local font;
the offline validator verifies the font digest. Inspect `result.differences`
for alpha, wrapping, alignment, padding, outline, background, or transforms
the live text layer renders differently. Check live output at its actual
screen size. A paused or reduced-motion design variant can omit the picture's
audio reaction while keeping the same text roles.

## Shape a text and image composition

Use a layout when the relationship between elements matters. Put a photo and a
story in a row for a landscape split. Adapt that row to a column for portrait.
Float a credit over the picture when it belongs to the footage. FreeJ measures
the type with SDL_ttf and uses Clay to resolve the same scene in a live layer
and a headless PNG. [Clay v0.14](https://github.com/nicbarker/clay/tree/v0.14)

Start from a working composition in `layouts.js` in the installed `editor/layouts` directory
(`examples/layouts` in a release). Call `archiveLayout(name, width, height,
assets)` with `split`, `cover`, `contact-sheet` or `lower-third`. Pass local
paths for `assets.font`, `assets.piksel` and `assets.wintercamp`. Each template
returns editable JSON. For instance, from the installed demo directory:

```javascript
include("layouts.js");
const assets = {font: "DejaVuSans.ttf", piksel: "freej-at-piksel2005.jpg",
                wintercamp: "dyne-at-wintercamp.jpg"};
const panel = new ImageLayer();
const scene = archiveLayout("cover", get_width(), get_height(), assets);
const report = panel.layout(scene, "cover-proof.png");
echo(JSON.stringify(report.boxes.plate));
add_layer(panel);
panel.start();
run();
```

Give each node a stable `id`. A container has `children` and flows them in a
`row` or `column`. An image leaf takes `image` and `imageFit` (`cover` crops
from the center, `contain` preserves the full frame). A text leaf takes `text`.
Set `width` and `height` in pixels, to `"fit"` for content or to `"grow"` for
available space. Width grows by default. Height fits except at the root where
it grows. Give photo slots a height. Use `gap` between siblings and `padding`
inside a box. Align children with `align` and `vertical`.

Typeset with the scene's font file, named `design.roles` and `design.colors`.
The layout reads size, foreground, background, padding and alignment from a
role, applies the matching portrait/landscape/square override, then the node's
own settings. Clay wraps text to the available width. Keep timed-title font
pins, outlines, safe areas and transforms in the timeline. For a live overlay,
attach the layer over the footage and call `set_blit("SRCALPHA")` on it. The
root defaults to transparent. A child's `overlay` object accepts a parent
`anchor`, signed pixel offsets `x` and `y`, and positive stacking order `z`.
Update the layout when the content or format changes. Move or filter the
resulting layer between updates.

For critique, save the scene beside its assets and run:

```sh
freej edit schema layout --json
freej edit layout scene.json -o proof.png --json
```

Use a new PNG filename. Omit `-o` for the geometry report alone. Inspect the
width, height, x, y and rendered line count under `boxes[id]`. Compare both
formats at delivery size. Check faces after a cover crop, the longest label
at the narrowest measure, and lower-third contrast over actual footage.

### Adapt a saved sequence to a named box

Set `layout_scene` to the project-relative Clay scene and set the video
clip's `transform.box` to a named box in that scene. Keep the scene the same
size as the sequence canvas. Use `transform.fit: "fit"` to keep the entire
slide visible and `transform.sampling: "lanczos"` to resize it with Lanczos.
Inspect `video[].destination` with `freej edit explain`, then play across the
title-to-slide cut. The scene's artwork appears during the bound clip.

The [keynote walkthrough](../guide/editor.md#assemble-and-revise-the-keynote)
uses its own scene with a named `stage` box. Check all four slide corners
and compare the space below the slide at the pause.

For Landscape and Portrait in one sequence, declare each view under
`layouts` and choose its ID in `default_layout`. Adapt the slide in the
Portrait entry with `clip_placements` referencing the stable video clip ID,
`box: "stage"` and `sampling: "lanczos"`. Keep the Landscape destination at
the full canvas. Use `title_placements` to set layout-specific x and y offsets
for one timed title. Inspect `resolved.layouts` with
`freej edit validate PROJECT --json`.
Open the sequence with `freej edit play PROJECT --layout Landscape` and
activate **Switch layout** at the same paused time to compare the framing.

### Typeset source-relative captions

Import with `freej edit import-srt FILE --json`. In `subtitle_attachments`,
bind the project-relative SRT to an asset ID and video stream index. Store
the returned `source_sha256` in `sha256` and use
`"source_time_base": {"num": 1, "den": 1000}`. Author cue times on the source
clock. Trimming and splitting its clip occurrences remap the captions to the
sequence.

Give each layout a `subtitle_style`. Set `visible: false` to hide captions.
In a visible layout set `visible: true`, `box` to a named box in
`layout_scene`, and `role` to a title role in `design.roles`. Use the role's
`wrap_width`, font pin, palette, anchor and four `safe` margins to typeset the
caption. Margins are relative to the named box. Compare `painted_bounds` and
the slide destination at the same frame in both layouts. The keynote uses
54 px DejaVu Sans, a top-center anchor and 64 px side margins. Move the
`caption-region` box below the Portrait slide in the scene JSON and
reopen the project. A project can pin a local Liberation Sans file in its role.

Use `edit validate PROJECT --json` to read the saved revision, subtitle
attachment ID, SRT digest and source cue ID. To edit one cue, save a
`set_caption` operation in a revision-checked patch and run
`edit patch PROJECT --patch FILE --dry-run --json` before applying. For
example, use `{"op":"set_caption","attachment":"captions","sha256":"<SRT digest>","cue":"srt-1","text":null,"hidden":true}`
to hide a cue across its occurrences. Supply a string with `hidden: false`
to show replacement text. Set `text: null` and `hidden: false` to restore the
imported caption, or apply the returned `inverse` to undo the last change
at its expected revision. `edit explain` shows the original `cue` and the
edited `caption`. On an SRT digest mismatch, inspect the pinned and reimported
cue identities before reapplying edits. The patch writes the project only.

For terminology review, save a `caption_glossary` array of rules with
`replacement` and `variants` in the project. For example, use
`{"replacement":"BIP SHRINCS","variants":["bib shrink","bib shrinks"]}`.
Run `edit suggest-captions PROJECT --attachment ID --json` to preview
matching whole words and phrases. FreeJ folds ASCII case, accepts spaces or
a single hyphen between words and considers the longest match first. Copy
the chosen cue `operation` objects into a patch with the report's
`expected_revision`. Apply via `edit patch`. Leave out any cue to keep its
current wording. The keynote's glossary includes an ambiguous “Shrink the
diagram.” suggestion. Review its meaning before applying a correction.

### Place live layers in Clay boxes

Use `measure_layout(scene).boxes` when you only need positions and sizes.
Attach each visual layer to the screen, then call `layer.place(box, fit)`.
A movie keeps playing and a generator keeps drawing into the assigned box.
The default `contain` centers the whole frame. Use `cover` for a centered crop
or `stretch` to fill both axes. The named boxes returned by
`ImageLayer.layout(scene).boxes` work the same way.

```javascript
const slots = measure_layout({width:get_width(), height:get_height(),
    root:{id:"stage", direction:"row", children:[
        {id:"interview", height:"grow"}, {id:"art", width:160, height:"grow"}
    ]}}).boxes;
add_layer(movie);
add_layer(generator);
movie.place(slots.interview, "cover");
generator.place(slots.art);
```

Add layers in back-to-front order for overlays. Clay chooses the rectangles,
and the screen's layer stack determines which live source is on top. Recompute
and reapply the boxes when the viewport or design changes. Call
`layer.place(null)` to return to its ordinary positioning.

### Choreograph an entrance, hold and exit

For a live show, include `motion.js` from the installed layouts directory.
Measure the resting slots once. Describe each cue in frames at the show cadence.
For example, at 25 fps this caption takes 12 frames to enter, stays for two
seconds, then takes ten frames to leave.

```javascript
const captionAt = layoutTransition(view, boxes.caption, {
    enter: {edge:"right", frames:12, fade:true},
    hold:50,
    exit: {edge:"bottom", frames:10, fade:true}
});
for (let frame=0; frame<=72; ++frame) {
    caption.place(captionAt(frame));
    run();
}
```

A sampled box has `opacity` between 0 and 1 and can place a playing movie,
text panel, generator or drawing. Prefer VectorLayer for a drawn panel and
[atomic transparent redraw](drawing.md#redraw-and-save-with-vectorlayer) of
its outline when supported. For the installed `traceLayoutBorder` helper,
place a transparent GeometryLayer in the same box and pass progress from 0
to 1. The helper uses
GeometryLayer's path-length reveal and transparent redraw. The installed
`transition-show.js` has the full shutter reveal, trace and exit. Inspect the
first visible frame, the resting composition and the last visible frame in
both formats. Keep a reduced-motion version with stationary fades and a
static outline.
