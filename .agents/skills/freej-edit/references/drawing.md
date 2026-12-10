# Direct a drawing in FreeJ

Prefer `VectorLayer` for live and saved drawing in Cairo-enabled builds.
Use its atomic redraw and cue APIs when the selected build exposes them.
Both layers support reusable distance paths. Use `GeometryLayer` for
existing geometry cues or when the build lacks the VectorLayer operation
the drawing needs.

## Draw curves and contours with VectorLayer

Start the path with `beginPath()` and `moveTo(x,y)`. Add straight segments
with `lineTo(x,y)`, a quadratic with `quadraticCurveTo(cx,cy,x,y)`, or a
cubic with `bezierCurveTo(c1x,c1y,c2x,c2y,x,y)`. The direct bindings round
these coordinates to integers. The scoped `draw()` target accepts fractional
coordinates. Use `closePath()` for a closed contour. Call `moveTo()` again
within that path to start another contour. Use `fill()` for the whole region
or `stroke()` for its outline. Each paint call consumes the current path.

In a `VectorLayer` at least 96×64, this paints an opaque plate and fills a
curve with a round cutout. The `fillStyle` binding selects a Cairo fill rule.
Value 1 is even-odd, which leaves holes where contours nest.

```javascript
function drawSeal(layer) {
    layer.set_color(20, 32, 54, 255);
    layer.fillRect(0, 0, 96, 64);
    layer.save();
    layer.fillStyle = 1;
    layer.beginPath();
    layer.moveTo(8, 32);
    layer.bezierCurveTo(8, 3, 74, 3, 88, 32);
    layer.quadraticCurveTo(48, 77, 8, 32);
    layer.closePath();
    layer.moveTo(58, 32);
    layer.arc(48, 32, 10, 0, 2 * Math.PI);
    layer.closePath();
    layer.fill(244, 181, 92, 255);
    layer.restore();
}
```

Keep the coordinates or drawing function if you want to paint the shape
again. Paint the first image before starting the layer. The Cairo surface
retains its pixels, so repaint a known background when redrawing and give
the engine a tick to publish the update before sampling it. See the
[two-layer show](layers.md#run-a-two-layer-show).

## Reveal a stroke by distance

On builds with `VectorLayer.path()`, create a path once with `moveTo()`,
`lineTo()`, `bezierCurveTo()` and `closePath()`. `path.length()` reports its
measured pixel length. Pass progress from 0 to 1 as `end` to
`layer.stroke(path, {end, color})` and use `path.pointAt(end)` for a moving
tip. Advance progress linearly for a constant-speed trace or ease it to
emphasize the start or arrival. The stroke and tip use the same path measure.

On each redraw, `layer.clear(0)` resets the surface to transparent. Draw the
stroke and any tip for that frame, then advance the show. Use the measured
path for a handwritten signature, a trace following a border, or an accent
that draws on behind a title. See [Choreography](choreography.md) for staging
and tying the reveal to the picture.

## Redraw and save with VectorLayer

Check the methods on a VectorLayer instance in the FreeJ binary that will
run the show. For a live transparent overlay, prefer `layer.draw(callback)`
when `typeof layer.draw === "function"`. Clear the scoped drawing target
to transparent first, then draw the entire overlay for that frame in the
same synchronous callback. The finished overlay replaces the previous
frame after the callback succeeds. Use the same pattern for a moving mask,
a cursor trail that fades out, or an outline that follows a panel.
On builds with `clear(0)`, use the direct redraw in
[Reveal a stroke by distance](#reveal-a-stroke-by-distance) for a frame-driven
show. Use GeometryLayer's `draw()` if the build lacks VectorLayer atomic
publication and the overlay needs that guarantee.

For a saved drawing, prefer the vector cue workflow when the build exposes
`layer.exportCue` and `layer.cueFrame`. Author the resolved frame commands
using that build's vector cue schema, including the canvas, cadence, layer
order, clear and drawing commands. Export with `layer.exportCue(path, JSONtext)`
to a fresh project-relative path and retain the returned SHA-256. Use
`layer.cueFrame(path, SHA256, frameIndex, layerIndex)` with a matching canvas
for standalone readback. For sequence playback and delivery,
[bind the cue over footage](#place-a-cue-over-footage) and validate with the
editor binary that will render it. Compare a representative live frame
with the saved preview at the same cadence before building a longer cue.

## Use GeometryLayer for existing cues and compatibility

| Drawing task | GeometryLayer operation |
|---|---|
| An open contour, a closed outline or a solid silhouette | Pass the vertices once to `polyline`, `polygon` or `polygon_fill`. |
| Scrub a reveal or shift an ink impression | In `layer.draw(g => { ... })`, clear with `g.clear(0)` and call `g.stroke(path, {end, offset, color})` for each impression. One successful callback publishes the complete overlay. |

Use the direct layer methods for filled polygons. Keep the path geometry
across ticks and put the frame-dependent progress and placement in the show
script. A path from either layer works with `VectorLayer.stroke(path, options)`
or `GeometryLayer.stroke(path, options)`. Use the shared `pointAt()` and
`tangentAt()` methods to position and orient the tip. Use Cairo's current-path
commands for full curves and [trim windows](#animate-paths-and-styles) for
partial strokes.

For a GeometryLayer cue, copy `scripts/fingerprint-show.js`, set `exportPath` to a
new project-relative filename such as `"fingerprint-v1.json"`, and run it inside
FreeJ from the project directory. The GeometryLayer instance's `exportCue(path, JSONtext)`
validates every frame before writing and returns the saved SHA-256 identity.
The default score retains its seed, reveal and plate displacement. To capture
controls, set `controlSamples` to ordered `{reveal, displacement}` samples;
reverse scrubbing is allowed. No keyboard/device state is read back later.

Use `layer.cueFrame(path, SHA256, frameIndex, layerIndex)` on a matching canvas
to replay a standalone cue. Add its layers in their saved order with
`SRCALPHA`. Each frame clears before replay; seeking never accumulates ink.
The versioned data supports clear, path stroke and filled tips, with straight
RGBA alpha and integer frame timing. Choose a new path for each revision;
existing output, unknown versions and geometry/command budget violations are
rejected. Paths may not contain `.`/`..` or traverse symlinks. See the
[manual's geometry cue contract](../guide/editor.md#save-a-standalone-geometry-cue).

## Place a cue over footage

To put the saved ink over footage, add a version-2 sequence `geometry_cues`
binding with its `id`, canonical relative `path`, `sha256`, rational `at`,
half-open cue-frame `range`, selected `layers` and `fit: "fit"`. For the
GeometryLayer fingerprint example, select `layers: [1]` for ink. Index 0 is
its opaque paper. Bindings overlay
video in array order, below titles and effects, and contain their canvas in
each layout with transparent letterbox. The selected frame is
`start + floor((sequenceTime-at)*cueCadence)`. Keep the cue interval inside
the sequence duration. See the [sequence example](../guide/editor.md#put-a-geometry-cue-over-footage).

Review with `play` or `preview --screen`, then use R after saving a new cue
and pin. A bad pin leaves the loaded picture and mix intact. Cue changes
invalidate previous review and delivery identities; `verify` checks the same
resolved drawing used on screen. Seeking never executes project JavaScript.

Run the [installed fingerprint show](#play-the-installed-fingerprint-show)
to reveal a whorl and slip one ink plate over a moving picture.

## Compose a two-ink print

Start with one visible action. In this study a dark crease leads the eye
through a folded strip of paper. Short, parallel marks build its shadow.
A rust-colored impression slips below the crease for one beat, then the
print rests.

| Direction | Decision | FreeJ action |
|---|---|---|
| shape | Lead with the crease. Let hatching give the fold some weight. | Draw the three segments in `crease` first, then add `hatches` from top to bottom. Check that the crease reads before the shadow fills. |
| extract | Name the inputs that make the print repeatable. | Record `seed` and the `paper`, `ink` and `accent` roles in `palette`. Compare the same integer frame twice with those inputs fixed. |
| colorize | Give the crease and shadow one dark ink. Reserve the warm ink for the second impression. | Set `palette.ink` for the crease and rows and `palette.accent` for the second crease. Look for each color along the edge where the impressions separate. |
| animate | Put one accent after the shadow has filled. Hold the view during the draw-on. | Displace the accent impression by `accentOffset` on frames 24–27. A live control can supply that value at the start of the cue. Check when the warm edge appears and where it settles. |
| quieter / bolder | Decide whether the shadow needs more air or the beat needs more separation. | Widen `spacing` for a quieter shadow. Increase `accentOffset` for a bolder beat. Compare the same cue in the two takes. |
| layout / adapt | Keep the fold intact in landscape and portrait. | Scale from the shorter canvas side and place the center at `centerY`. Run at 320×180 and 180×320. Check the strip's edges and the paper around it. |
| critique / polish | Check that the reveal, accent and rest each read at show speed. | Watch the frames in the cue sheet. Set `reducedMotion` to see the composed still and compare it with the resting frame. |

Closer hatch rows leave less paper showing, so the shadow reads darker.
Wider gaps let the paper through and lighten the same area. Generate the
endpoint variations once from a seed, then keep the marks in drawing
order. A later frame uses a longer prefix of the same list. To draw one
frame on its own, repaint the paper and replay that prefix with the
accent for that frame. Keep the seed, palette and performer value with
the frame when comparing two takes.

Treat the two inks as printing plates on the same sheet.
The key impression carries the crease and hatches. The accent impression
reuses the crease coordinates and leaves the rest of the sheet clear.
Once the key is legible, shift the accent a few pixels so a warm edge
peeks out beneath it. Draw the accent first and the key impression over it
on the same VectorLayer.

## Cue sheet

Use inclusive frame ranges at 24 fps. The paper and the viewport stay
fixed throughout.

| Frames | Subject and action | Layer movement | Performer control | Reduced motion |
|---|---|---|---|---|
| 0 | Paper is bare | Hold | Start the score | Show the finished print |
| 1–20 | The crease draws attention and the shadow fills | Hold | Let the ordered marks play | Hold the finished print |
| 21–23 | The eye can take in the whole fold | Hold | Wait for the accent cue | Hold the finished print |
| 24–27 | The second impression slips out below the crease | Move the accent layer down | Set the amount through `accentOffset` | Hold the finished print |
| 28–47 | Both inks settle into the print | Settle the accent to one pixel at the example sizes, then hold | Leave the image on its rest | Hold the finished print |

## Run the installed hatch study

The shipped GeometryLayer example runs on builds without Cairo. For new
live drawings, start from the [VectorLayer print study](#worked-two-ink-example).

Set `SKILL` to the absolute path of the installed `freej-edit` directory.
A CMake install places it under
`share/doc/freej/skills/freej-edit` in the install prefix. The static release
has it under `.agents/skills/freej-edit` in the extracted FreeJ directory.
The release installer also makes it available at
`$HOME/.agents/skills/freej-edit`.

With the matching `freej` binary on PATH, run from any working directory.
For example, after installing the static release with its installer:

```sh
export PATH="$HOME/.local/bin:$PATH"
SKILL="$HOME/.agents/skills/freej-edit"
work=$(mktemp -d)
cd "$work"
freej -c -D 1 -s 320x180 -j "$SKILL/scripts/hatch-study.js"
```

Look for the pale paper, the first marks at the top, then the full blue
shadow. The script prints `Hatch study rendered 48 frames` and exits with
status 1, the classic host's startup-script quit status. For a terminal-only
check, set `SDL_VIDEO_DRIVER=dummy` when launching.

Copy the script into your working directory to try a variation. Set
`spacing` to 8 and compare the finished shadow with the default spacing
of 4. Set `lastFrame` to 16 to stop partway through the same reveal, or
set it to 4 for bare paper. Keep `seed` fixed when comparing spacing or
frame numbers. A new seed changes the small endpoint variations.

## Worked two-ink example

Save this classic FreeJ script as `print-study.js` in your working
directory. With your FreeJ executable on PATH, run from that directory.

```sh
freej -c -D 1 -s 320x180 -j print-study.js
```

The script draws 48 frames, prints `Print study rendered 48 frames` and
calls `quit()`. Startup-script quit returns status 1. For a terminal-only
check, set `SDL_VIDEO_DRIVER=dummy` when launching.

```javascript
const spacing = 4;
const accentOffset = 2;
const seed = 1207;
const reducedMotion = false;
const palette = {
    paper: [247, 235, 213, 255],
    ink: [32, 45, 54, 255],
    accent: [176, 75, 43, 255]
};

const width = get_width(), height = get_height();
const scale = Math.min(width, height) / 180;
const centerY = height * (height > width ? 0.46 : 0.5);
const x = value => Math.round(width / 2 + value * scale);
const y = value => Math.round(centerY + value * scale);
const sheet = new VectorLayer(width, height);
sheet.set_color(...palette.paper);
sheet.fillRect(0, 0, width, height);
if (!add_layer(sheet)) throw new Error("Could not attach VectorLayer");
sheet.start();
sheet.lineWidth = 2;
sheet.lineCap = "round";

const crease = [[-54, 9], [-12, 1], [24, -8], [54, -10]];
const hatches = [];
let state = seed >>> 0;
for (let row = -34; row <= 34; ++row) {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    if ((row + 34) % spacing !== 0) continue;
    const inset = Math.round(Math.abs(row) * 0.8);
    hatches.push([[-52 + inset, row + 9], [52 - inset, row - 9 + (state >>> 30)]]);
}

function contour(points, color, offset = 0) {
    const [[firstX, firstY], ...rest] = points;
    sheet.beginPath();
    sheet.moveTo(x(firstX), y(firstY + offset));
    for (const [px, py] of rest) sheet.lineTo(x(px), y(py + offset));
    sheet.stroke(...color);
}

set_clear_all();
set_fps(24);
for (let frame = 0; frame < 48; ++frame) {
    sheet.set_color(...palette.paper);
    sheet.fillRect(0, 0, width, height);
    if (reducedMotion || frame >= 24) {
        contour(crease, palette.accent, reducedMotion || frame >= 28 ? 1 : accentOffset);
    }
    if (reducedMotion || frame >= 1) contour(crease, palette.ink);
    const count = reducedMotion ? hatches.length
        : Math.floor(hatches.length * Math.min(frame, 20) / 20);
    for (let row = 0; row < count; ++row) contour(hatches[row], palette.ink);
    run();
}
echo("Print study rendered 48 frames");
quit();
```

For **“make the hatching quieter”**, change `spacing` from 4 to 8. At
the end of the reveal, look for more paper between the lines while the
crease keeps its place.

For **“make the beat bolder”**, start from the original settings and
change only `accentOffset` from 2 to 6. During the accent cue, look for
more separation between the two impressions. Check the same resting
alignment after the cue.

## Play the installed fingerprint show

The whorl grows from the inside out. A gold tip follows the active ridge,
then disappears when the print is complete. Two rust ridges show through
in register. At the accent, the rust plate slips sideways and the dark
plate holds. Both use the same seeded paths wherever the plates overprint.

Set `SKILL` to the absolute path of your installed skill, as for the hatch
study above. For an extracted static release, use its `bin` on PATH and its
bundled skill. Replace `/absolute/path/to/freej` with the extracted directory.

```sh
export PATH="/absolute/path/to/freej/bin:$PATH"
SKILL="/absolute/path/to/freej/.agents/skills/freej-edit"
work=$(mktemp -d)
cd "$work"
SDL_VIDEO_DRIVER=dummy freej -c -D 1 -s 640x360 -j "$SKILL/scripts/fingerprint-show.js"
```

The scripted score prints `Fingerprint show rendered 80 frames` and exits
with status 1 when the startup script calls `quit()`. Leave out
`SDL_VIDEO_DRIVER=dummy` to see the window. Change `-s` to `360x640` for
portrait.

To play the same drawing with the keyboard, run this from your working
directory with `SKILL` and PATH set as above:

```sh
sed 's/^const live = false;$/const live = true;/' \
    "$SKILL/scripts/fingerprint-show.js" > fingerprint-live.js
freej -c -D 1 -s 640x360 -j "$PWD/fingerprint-live.js"
```

Focus the FreeJ window. Left and Right scrub backward and forward in
5% steps. Home clears the whorl and End shows all its ridges. Hold J to
slip the rust plate left, or L to slip it right. Release to bring that plate
back into register. These keys work at any reveal position. Esc ends
the show.

### Score at 24 fps

| Frames | Subject and action | Layer movement | Performer control | Reduced motion |
|---|---|---|---|---|
| 0–6 | Hold on open paper | Paper drifts behind the fixed view | Home | Hold the complete registered print |
| 7–38 | Trace from the core outward. Frame 22 is the half reveal | Only the active ridge grows over the paper | Left / Right scrub | Hold the complete registered print |
| 39–45 | Hold the completed silhouette | Paper drifts | End | Hold the complete registered print |
| 46–54 | Slip the rust impression. Frame 50 is peak displacement | Rust plate moves right and returns | Hold J or L | Hold both plates in register |
| 55–79 | Rest on the complete print | Paper drifts | Release J or L | Hold the complete registered print |

| Direction | Decision | FreeJ action |
|---|---|---|
| shape | Lead with the whorl as it opens outward | Follow `reveal` from 0 to 1. Look for the inner ridges before the outer outline reads. |
| extract | Keep the mark order and ink roles repeatable | Keep `seed` and `palette` fixed when comparing two takes at equal control values. Change `seed` to vary the edges and gaps. |
| colorize | Give the outline to the dark ink and reserve rust for the second impression | Edit `palette.key` or `palette.accent` in packed `0xRRGGBBAA` form. Check the two rust ridges at rest and the exposed warm edges during the slip. |
| animate | Put the accent after the reveal | `fingerprintCue` drives `reveal` and signed `displacement` independently. The keyboard uses those same controls. |
| quieter / bolder | Decide how far the second impression should slip | Set `accentPixels` to 3 for a quieter beat or 12 for a bolder one. Compare frame 50 with the default 9. The script rounds the setting to whole pixels and caps it at 16 pixels or 4% of the shorter viewport side, rounded down, whichever is smaller. |
| layout / adapt | Keep air around the whorl and preserve its shape | Run at 640×360 and 360×640. The shorter side sets the scale and the portrait center sits slightly above mid-frame. Check the outermost ridges and surrounding footage. |
| critique / polish | Compare the opening, tip, slip and rest | Run the score with the window open and watch the cue at each stage. Use the live keys to hold a pose for closer inspection. Set `reducedMotion` to `true` for a registered print over still paper. |

To substitute footage, copy the script and set `moviePath` to the absolute
path of a local movie, such as `"/home/artist/river.mov"`. Launch your copy
with either command above. FreeJ places the movie with a centered cover crop
under the `SRCALPHA` drawing layer. Look for contrasting ink over the
busiest part of the clip. The reduced-motion setting stills the generated paper
and holds the ink plates in register. A selected movie keeps playing.

Each drawing clears the transparent overlay once inside `draw()`. Both
plates and the tip publish together. `stroke(..., {end, offset, color})`
uses the measured ridge prefix, and `pointAt(end)` places the tip at its
endpoint. For replay, keep reveal and displacement with the frame. The
overlay can then be drawn from any saved controls, in any order.

## Draw and save a moving VectorLayer overlay

With a Cairo-enabled FreeJ, use `VectorLayer.draw(g => { ... })` to replace
or extend the overlay in one frame. `g.clear()` or `g.clear(0)` clears to
transparent black. Put it first to skip copying the current canvas. Omit
it to accumulate ink. The callback starts with a fresh path and inherits
the layer's current style and transform. An exception, rejected operation,
or unbalanced save and restore discards the frame. Use the target inside
the synchronous callback and use `SRCALPHA` when adding the layer to a show.

The version 1 `freej-vector-cue` uses each frame's numeric `controls` as
metadata and stores an ordered command array for each layer. Every array
starts with `["clear"]` or `["clear", packedColor]`. Save commands with the same
arguments used in the scoped target.

| Commands | Arguments |
| --- | --- |
| `clear`, `color` | `clear([packedColor])` and `color(packedColor)` or `color(r, g, b[, a])` |
| `beginPath`, `moveTo`, `lineTo`, `closePath` | Start, move, extend, or close the current contour |
| `quadraticCurveTo`, `bezierCurveTo` | Control points followed by the endpoint |
| `rect`, `arc` | Rectangle `x, y, width, height` or arc `x, y, radius, start, end` in radians with at most one turn |
| `setFillRule`, `setLineWidth`, `setLineCap` | `"nonzero"` or `"evenodd"`, width in pixels, and `"butt"`, `"round"` or `"square"` |
| `fill`, `stroke`, `fillRect`, `circle_fill` | Paint the current path, a rectangle, or a circle. A circle accepts an optional packed color |
| `save`, `restore`, `translate`, `scale`, `rotate` | Balance state changes per frame. Coordinates and angles use pixels and radians |
| `push_color`, `pop_color` | Save and restore the current ink |

`set_color()` and `stroke(path, options)` also work on the live target.
In saved cues, use path commands and `stroke` to preserve the original
Bézier controls and native Cairo fill. Saved layers start with Cairo's
default drawing state and replay independently. Run
`freej edit schema vector-cue --json` for the format and see the
[manual](../guide/editor.md#save-and-replay-a-cairo-vector-cue) for replay.

For a one-second overlay, use the installed `scripts/vector-overlay.js`.
Run these commands from a new project directory containing a local clip
named `footage.mov` with at least one second of picture. Set `SKILL` to the
absolute path of the installed `freej-edit` directory and put `freej` on
PATH. Use `--video-stream` with the sequence helper if the clip has multiple
video streams.

```sh
SDL_VIDEODRIVER=dummy freej -s 320x180 -j "$SKILL/scripts/vector-overlay.js" > vector-show.log
python3 "$SKILL/scripts/start_sequence.py" sequence.json --video footage.mov --duration 1 --fps 24 --size 320 180
python3 - <<'PY'
import json
from pathlib import Path

log = Path("vector-show.log").read_text().splitlines()
binding = next(json.loads(line.removeprefix("VECTOR_CUE "))
               for line in log if line.startswith("VECTOR_CUE "))
project = Path("sequence.json")
document = json.loads(project.read_text())
document["geometry_cues"] = [binding]
project.write_text(json.dumps(document, indent=2) + "\n")
PY
freej edit validate sequence.json
freej edit preview sequence.json --screen
freej edit render sequence.json -o vector-over-footage.mkv
```

The show exits with FreeJ's normal scripted quit status of 1 after writing
`vector-overlay-v1.json` in the project directory. The binding contains its
SHA-256 and selected frame range. The moving ink has a transparent hole
through which the footage shows. Standalone replay uses
`vector.cueFrame("vector-overlay-v1.json", sha256, frame, 0)` on a 320×180
VectorLayer. Change `exportPath` to a new filename to publish a revision.

## Animate paths and styles

Build geometry with `path()` and keep it across frames. Both layers expose
`length()` in pixels, normalized `pointAt(p)` and `tangentAt(p)`, and pixel-distance
`pointAtDistance(d)` and `tangentAtDistance(d)`. Tangents are unit vectors
along the same measured segments used for stroke reveals. At an exact corner
or contour break the tangent comes from the preceding segment. A path with
only an anchor has a position and returns `null` for tangent queries.

`path.trim(start, end[, phase])` returns a new path. Clamp the two endpoints
to the normalized range `[0, 1]`, order them, then shift the window by
`phase` turns of the measured path. A wrapped window joins at a single closed
contour's seam and keeps distinct contours disconnected. Equal endpoints
produce an empty path. A full window keeps the original path. This modifier
uses the shared measured segments. For a Cairo command list, build the
current path and call `trimStroke(start, end[, phase])` to paint and consume
its measured window with the current stroke style.

```javascript
const route = layer.path().moveTo(30, 95)
    .bezierCurveTo(85, 15, 205, 155, 285, 65);
function paint(progress) {
    const [x, y] = route.pointAt(progress);
    const [dx, dy] = route.tangentAt(progress);
    layer.draw(g => {
        g.clear();
        g.color(0x71d9e8ff);
        g.lineWidth = 3;
        g.lineCap = "round";
        g.lineJoin = "round";
        g.setLineDash([6, 3], -progress * 24);
        g.stroke(route.trim(Math.max(0, progress - 0.25), progress));
        g.setLineDash([]);
        g.save();
        g.translate(x, y);
        g.rotate(Math.atan2(dy, dx));
        g.moveTo(-8, -4);
        g.lineTo(0, 0);
        g.lineTo(-8, 4);
        g.stroke();
        g.restore();
    });
}
```

These VectorLayer drawing commands also work in saved `freej-vector-cue`
frames.

| Scope | Commands |
| --- | --- |
| Stroke | `setLineCap("round")`, `setLineJoin("round")`, `setMiterLimit(n)`, `setLineDash(lengths[, offset])`, and `setDashOffset(offset)` |
| Transform | `save()`, `transform(a, b, c, d, x, y)`, and `restore()` compose nested affine transforms |
| Clip and group | `clip()` consumes the current path under its fill rule. `beginGroup()` and `endGroup([opacity])` apply opacity to the composited group |
| Alpha mask | Inside a group, `beginMask()`, paint the mask, then `endMask()`. To cut a hole, clear the mask to opaque white, build a path, and call `erase()` to clear the filled area |
| Gradient | `beginLinearGradient(x0, y0, x1, y1)` or `beginRadialGradient(x0, y0, r0, x1, y1, r1)`, then two or more ordered `addGradientStop(position, packedColor)` calls and `useGradient()` |

Load the authoring helpers with `include("lib/vector-motion.js")`. Sample
the frame time with `VectorMotion.time(seconds, {start, duration, rate,
offset, index, stagger, mode})`. Modes are `"clamp"`, `"repeat"`, and
`"pingpong"`. Feed the result to `VectorMotion.ease(progress, style)`. Use
`VectorMotion.spring(seconds, frequency, damping)` for a deterministic
spring response, including overshoot. `Picture.valueAt` remains available
for rational keyframe times.

- `VectorMotion.morph(from, to, progress)` interpolates ordered path-command
  lists with matching contour order, command type, and control count.
- `VectorMotion.pivot(x, y, {angle, sx, sy, dx, dy})` makes an affine matrix.
  Pass it to `g.transform(...matrix)` or to `VectorMotion.repeat(commands,
  copies, matrix)` as the incremental step.
- `VectorMotion.offset(path, distance[, steps])` makes a sampled normal-offset
  contour from a single open path. `VectorMotion.ribbon(path, width[, steps])`
  makes a fillable variable-width outline from a width number or callback.
  Both produce ordinary path commands. Tight bends can produce overlapping
  edges. Use the fill rule or a mask to resolve the visible coverage.
  Reusable path union, intersection, and difference across arbitrary
  contours remain geometry operations outside this authoring API.

Bake helper results into each saved frame's command arrays. The cue reader
evaluates those commands at the requested frame. Geometry, styles, group
state, and trim modifiers stay separate, following the organization of the
[Lottie shape model](https://lottie.github.io/lottie-spec/latest/specs/shapes/).

## Export a transparent frame

For a saved version-2 sequence, request an exact rational time in seconds.
Use `--frame N` to sample at the beginning of output frame N.

```sh
freej edit frame sequence.json --time 7/48 --alpha straight -o overlay.png --json
freej edit frame sequence.json --time 7/48 --alpha premultiplied -o overlay.rgba --json
```

PNG uses straight alpha. A raw `.rgba` file can use either association.
Its report gives the width, height, row stride, and alpha association. The
bytes are in RGBA order from the top left. Empty canvas pixels are transparent.
Titles, layout artwork, geometry and vector cues, and clip opacity composite
over that canvas. Picture clips use the editor's existing RGB video decoder.

In a live script, call `layer.rgba("straight")` or
`layer.rgba("premultiplied")` on a VectorLayer. The result contains `width`,
`height`, `stride`, `alpha`, and `pixels` as a `Uint8Array`. Draw the desired
time with `layer.draw()`, then read the result. If you request pixels from
inside the callback, you get the previous complete frame.

## Add a stroke glow

Load `include("lib/vector-glow.js")` and pass a list of Cairo path commands
to `VectorGlow.stroke()`. The recipe takes the same stroke mask for each
halo, blurs it at two radii, tints each result, and draws the sharp core last.

```javascript
const marks = VectorGlow.stroke([
    ["moveTo", 28, 95],
    ["bezierCurveTo", 90, 15, 225, 160, 288, 70],
], {
    width: 3,
    wideRadius: 9, wideTint: 0x4488ffff, wideGain: 0.8,
    narrowRadius: 3, narrowTint: 0x99ccffff, narrowGain: 0.9,
    coreColor: 0xf0fbffff, coreOpacity: 0.7,
});
layer.draw(g => {
    g.clear();
    for (const [command, ...args] of marks) g[command].apply(g, args);
});
```

Animate `wideGain` and `narrowGain` independently of `coreOpacity`. Save
the same command array after a clear in a vector cue to replay the glow
without the show script. The underlying `blurMask(radius)` command works
inside an alpha mask and blurs coverage in canvas pixels using two
separable box passes. Increase canvas padding to keep the outer halo
inside the rendered overlay.
