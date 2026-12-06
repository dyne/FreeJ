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

From an extracted runtime, run the example into a new directory:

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
