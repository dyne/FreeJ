# Layers and frei0r controls

## Play Blender parts over video

For a live Blender GLB show, first check `typeof BlenderLayer === 'function'`.
The Linux static release uses Ray on the CPU. Linux compatibility builds
require `FREEJ_WITH_BLENDER=ON`, host EGL and a graphics driver. In the static
release, run `examples/javascript/blender-playback/show.js` from its
directory with `freej -s 128x96 -j show.js`. It ships the original sampled
Blender model, moving FFV1 footage and a decoded-file click cue; no Blender or
external command is needed to play it. OFF builds explain the missing feature.

Create `new BlenderLayer(width, height)` and call `open(path)` with a
self-contained GLB. Use `parts()`, `clips()` and `cameras()` to list named
objects, authored animations and cameras before calling `selectClip(id)`
or `selectCamera(id)`. Keep fresh inventory IDs. Attach the layer with
`add_layer(scene)` and use `set_blit('SRCALPHA')` to place 3D objects,
logos or animated titles over footage. For beats use
`scene.setPart(id, {scale:[1.4,1.4,1.4]})`; use `clearPart(id)` to restore the
current authored sample. Controls use local glTF meters/+Y-up and intrinsic
XYZ Euler radians. Successful reopen invalidates old IDs; duplicate names and
reserved ID-shaped names require fresh IDs. A paused show redraws controls at
its frozen time. Use `pause(); sample(seconds)` for exact publication before
capture; live controls otherwise queue the next redraw. This is JavaScript
playback, with no new saved-edit YAML syntax.

Use the [Blender export guide](../guide/blender-export.md) for named
objects and actions, embedded resources and sampled animation. Bake
CUBICSPLINE animation to LINEAR or STEP. The
[BlenderLayer JavaScript API](../guide/blender-javascript.md) documents the
supported scene data, camera and light defaults, and layer methods.

## Present a PDF deck

Native PDF-enabled builds expose `PDFLayer`; check
`typeof PDFLayer !== "undefined"` before constructing it. The stock static
archive and installer keep PDF disabled. The opt-in `static-pdf` archive and
enabled compatibility builds support local, read-only decks through Poppler.
WASI has no PDFLayer.

The installed example is `examples/javascript/pdf-slides` in an extracted
runtime, or `share/doc/freej/scripts/javascript/examples/pdf-slides` below a
CMake prefix. Run from that directory with `freej -s 640x360 -j show.js`.
N/PageDown advances, P/PageUp goes back, and Home/End selects either end.
`freej -s 640x360 -j capture.js > portrait.ppm` captures the exact second page
as RGB PPM; startup `quit()` returns status 1 after successful output.

Create `new PDFLayer(width,height)` and open a local PDF. Pages are one-based;
`pageCount` and `readyPage` are read-only. Assign `layer.page` for live
navigation: cold requests keep the previous ready slide visible. Call
`layer.setPageSync(page)` for deterministic capture/replay, then inspect the
published layer with `picture_sample(layer,0)`. Keep it attached to a screen.
Slides contain-fit their CropBox/orientation, with white paper and transparent
letterboxing. The per-layer pixel cache starts at 64 MiB with LRU eviction;
parsed-document and decoder memory is additional. The example's README and
`pdf-builds.md` describe errors, portable decoder/font limits and measured cost.

## Follow a recorded soundtrack

Start with the native [beat-sync sequence](../examples/beat-sync/sequence.yaml).
The bundled click track makes the upper pink card flash on confirmed beats
and moves the mint card across the lower row between beats. Set `SKILL` to
the FreeJ skill directory. In a writable working directory, copy the example
and run the normal native edit commands.

```sh
cp -R "$SKILL/examples/beat-sync" .
cd beat-sync
freej edit validate sequence.yaml
freej edit play sequence.yaml
freej edit render sequence.yaml -o beat-sync.mkv
freej edit verify sequence.yaml beat-sync.mkv
```

Press Q to leave the player before rendering. The edit plays its own
soundtrack without a capture device. Use `freej edit explain sequence.yaml
--frame 80` to inspect the raw feature and mapped control at frame 80. The
[file-driven JS show](scripting.md#script-beat-timing) uses the same WAV file.

Set `analysis.detector` to `btrack-v1` for beat reactions. Each reaction
maps `bias + gain × feature` into `min` through `max`. Keep the bounds
within the destination control's domain. Zero `attack` and `release`
follow the target directly. Positive values smooth rising and falling
changes in seconds. Use a numeric effect parameter for a filter reaction.
Find its installed plugin ID and parameter ID with `freej edit capabilities`.
Place the filter and address its occurrence as `target.kind: effect`,
`target.id` and `target.parameter`. Give each destination one driver.

| Feature | Use |
| --- | --- |
| `beat_pulse` | Switch or flash on a beat. The value is 1 for the configured `pulse_duration` and 0 otherwise. Its rational duration defaults to 1/10 second and accepts 1/1000 through 1 second. A pulse between picture frames can be invisible in the rendered frame sequence. |
| `beat_phase` | Sweep a position or filter value from 0 toward 1 between adjacent confirmed beats. It returns 0 after the last beat and through gaps longer than 1.5 local periods. |
| `beat_bpm` | Map the local estimate in BPM. At a long gap or the end, the value returns to 0 after one local period. |

Use `pre:TRACK_ID` for the soundtrack after clip fades and before track gain,
mute, or ducking. The example uses `pre:rhythm`. Use `post:TRACK_ID` to
include those track controls, or `master` to follow the audible mix.
`source:CLIP_ID` isolates a clip before fades. Every tap uses sequence
time, including clip trims, placement and track delay. The example trims
the first half second and places the excerpt at sequence second one.
All three beat features return zero before acquisition. Beat tracking
estimates pulse and tempo. For a cue on the first beat of each bar, author
explicit bar markers on the timeline.

See [file analysis and reproducible audio controls](../guide/editor.md#file-analysis-and-reproducible-audio-controls)
for supported targets and exact timing. For frequency-driven motion, use
[live FFT bands](#follow-live-sound) or [a saved frequency band](#follow-a-frequency-band-in-a-saved-edit).

## Animate retained SVG

Use native `SVGLayer(width, height)` or `LunaSvgLayer(width, height)` to load
artwork once and address its groups and parts. Use `SvgAsset` inside a browser
or Node scene. The [SVG layer and element reference](svg.md) covers both hosts
and shows how to run the bundled bolt and washer example.

## Draw with VectorLayer

Use `new VectorLayer(width, height)` in a Cairo-enabled build. For an animated
overlay, draw one complete frame with `layer.draw()`. For a filtered subset
of that drawing, send its commands to `g.effectGroup()`.
See [VectorLayer drawing and saved cues](drawing.md#draw-and-save-a-moving-vectorlayer-overlay)
and [filtering part of a layer](drawing.md#filter-part-of-a-vectorlayer).

Call `layer.set_position(x,y)` to move the layer in the ordinary stack.
A Picture node reading the layer sees its pixels before screen placement.
Use [`Picture.filter(screen, …)`](../guide/scripting-picture.md) to grade
the composed screen.

## Add a frei0r generator

List the plugins from the binary that will run the show or export the edit.
Use `plugin_type` to distinguish a zero-input `source`, a one-input `filter`,
and `mixer2` and `mixer3` plugins.

```sh
freej edit capabilities --json > capabilities.json
jq '.effects[] | select(.plugin_type == "source") | {id, display_name, registration}' capabilities.json
jq '.effects[] | select(.id == "builtin:brightness") | {id, registration, parameters}' capabilities.json
jq '.effect_geometry' capabilities.json
```

In a show, `Picture.catalog()` exposes the same inventory. The installation
also generates `frei0r-index.md` and `frei0r-reference.md` in this skill's
references directory. A generator takes the descriptor's **registration**
in `new GeneratorLayer(width, height, registration)`. Attach it to a screen,
start it and let the engine publish a frame before sampling it. Use the
descriptor's **stable ID** for Picture operations or saved placements.

`generator.parameters` lists the generator's parameter names. The JavaScript
GeneratorLayer interface currently exposes those names for inspection.
For parameterized motion around a generator, drive a filter on its output or
a mixer that takes its output as one of the inputs.

## Filter and mix layers

- `Picture.filter(input, id, parameters)` takes one layer, Picture node or
  initialized screen. Filter an input before mixing to grade that one image,
  or put the filter after the mixer to grade the result.
- `Picture.mix(id, [a,b], parameters)` takes two ordered inputs for a mixer2.
  Supply a third input for a mixer3 and check the plugin's documented input
  order, including any matte. Use equal-sized inputs within
  `effect_geometry`. `Picture.transition(a,b,{style,progress})` provides
  named transitions such as `dissolve` and `wipe-left`.
- For the ordinary live layer stack, create `new Filter(registration)`, attach
  it with `layer.add_filter(filter)`, then inspect `filter.parameters` for
  names, types and descriptions. `filter.set_parameter(name,value)` takes the
  exact display name for numeric, Boolean and position controls. Use the
  Picture API for its supported typed controls, including colors.

Saved edits put one-input filters in [clip, track or master chains](automation.md).
Use [transitions or composites](../guide/editor.md#installed-effects-and-timeline-controls)
for saved mixers. A transition joins adjacent clips with sufficient source
handles and drives an explicit progress parameter. A composite supplies
`id`, `plugin`, `parameters`, `at`, `duration` and two or three ordered
`inputs` by clip occurrence ID. Each clip must cover the entire interval
on the same video track. The mixer receives full-canvas images.

### Run a two-layer show

Save this as `layers.js` and run `freej -s 96x64 -j /absolute/path/layers.js`
from the extracted release's `examples` directory, where `lib/picture.js`
is bundled. In a source checkout, launch from `scripts/javascript`.
The show fades from a vector plate to a test card and applies a pulsing grade.
It needs a build with Cairo and the three catalog entries used below.

```javascript
include("lib/picture.js");

if (typeof VectorLayer !== "function" || typeof GeneratorLayer !== "function") {
    throw new Error("This FreeJ build needs VectorLayer and GeneratorLayer");
}
const screen = new Screen();
const width = 96;
const height = 64;
const plate = new VectorLayer(width, height);
plate.set_color(20, 32, 54, 255);
plate.fillRect(0, 0, width, height);
plate.beginPath();
plate.arc(48, 32, 16, 0, 2 * Math.PI);
plate.fill(244, 181, 92, 255);
plate.beginPath();
plate.moveTo(12, 48);
plate.lineTo(84, 48);
plate.lineWidth = 3;
plate.lineCap = "round";
plate.stroke(117, 231, 207, 255);

const source = Picture.catalog().effects.find(effect =>
    effect.plugin_type === "source" && effect.id === "builtin:test_pat_B"
);
if (!source) throw new Error("Choose an installed test card generator");
const card = new GeneratorLayer(width, height, source.registration);
screen.add_layer(plate);
screen.add_layer(card);
plate.start();
card.start();

const cadence = {num: 25, den: 1};
const mix = Picture.mix("builtin:xfade0r", [plate, card], {
    p1: seconds => Math.min(1, seconds / 2)
});
const grade = Picture.filter(mix, "builtin:brightness", {
    p1: seconds => 0.5 + 0.2 * Math.sin(2 * Math.PI * seconds)
});

set_fps(25);
const deadline = Date.now() + 3000;
for (;;) {
    try {
        picture_sample(card, 0);
        break;
    } catch (error) {
        if (!String(error).includes("no published frame") || Date.now() >= deadline) {
            throw error;
        }
        run(0);
    }
}
for (let frame = 0; frame <= 50; frame++) {
    grade.render(screen, {frame, cadence});
    run(0);
}
grade.dispose();
mix.dispose();
echo("Layer show complete");
quit();
```

For a headless rehearsal, set `SDL_VIDEO_DRIVER=dummy` and add `-c -D 1`.
Check for `Layer show complete`; scripted startup `quit()` returns status 1.
When replacing a graph in a continuing show, dispose the output before its
inputs. Use `node.sample({frame, cadence})` to read back pixels at chosen
frames. A stateful effect needs the same frame history for reproducible probes.

## Animate a parameter

Read each descriptor's `parameters` array before wiring a control. Match its
`display_name` and `type` to the intended control and use its stable `id`
such as `p1`. Check `supported`, `default`, `domain` and `interpolation`.
Brightness `p1` has a 0–1 domain with a midpoint default of 0.5.
For interactive controls normalize the input, clamp it and map it into
the desired subset of the parameter's domain.

A Picture parameter accepts a typed constant, a callback `(seconds, clock)`
sampled at the supplied frame time, or a keyframe control. Use frame and
rational cadence for repeatable timing. `node.set(parameters)` replaces the
parameter map, so supply every control you want to keep. A saved project can
use the same keyframe shape under a placement's `parameters` mapping.

```yaml
p1:
  value: 0.5
  interpolation: ease-in-out
  keys:
    - {at: {num: 0, den: 1}, value: 0.5}
    - {at: {num: 3, den: 2}, value: 0.75}
    - {at: {num: 3, den: 1}, value: 0.5}
```

Order keys by strictly increasing rational seconds. Numeric controls can
use `hold`, `linear` or `ease-in-out`; other supported types use `hold`.
Confirm the placement's clock before assigning times. To transfer a live
callback to a saved project, sample its output into keyframes and validate
the resulting sequence.

## Follow live sound

Check that `AudioJack` is available. Run `pw-link -o` and choose the actual
PipeWire output port in `node:port` form. `AudioJack(port, window, rate)`
opens that live audio input. Match the rate to the source. Call `fft()` once
per video frame and take one `get_harmonics()` snapshot. Older builds can read each of the 16
values with `get_harmonic(index)` after the same FFT call.

The 16 buckets group FFT bins. For a window of 1024 at 48 kHz, bucket 3
(zero-based) covers bins 3 and 4, centered at about 141 Hz and 188 Hz.
Bin centers are `bin * rate / window`. The built-in groups are fixed by bin
index, so changing window size or rate changes their Hz coverage. Calibrate
the relative readings on the actual input during quiet and strong passages.

In the two-layer show, insert this setup before its frame loop and call
`updateGradeFromSound()` just before `grade.render(...)`. For a continuous
show, update the grade and render in a `TriggerController`'s `frame` callback,
then call `register_controller(trigger)` during show setup. Set `quiet` and
`strong` from your own readings with `strong > quiet`.

```javascript
const audio = new AudioJack("node:port", 1024, 48000);
const quiet = 0.1;  // Replace with a measured quiet reading.
const strong = 1.0; // Replace with a measured strong reading.
let level = 0;
function updateGradeFromSound() {
    audio.fft();
    const raw = audio.get_harmonics()[3];
    const target = Math.max(0, Math.min(1, (raw - quiet) / (strong - quiet)));
    level += 0.2 * (target - level);
    grade.set({p1: 0.5 + 0.25 * level});
}
```

To drive the crossfade instead, apply the same envelope as `mix.set({p1: level})`.
If the picture stays flat, inspect the raw bucket first, then the clamped
level and the parameter value. The offline analyzer uses a different scale.

## Follow a frequency band in a saved edit

Put these settings in `analysis-settings.json`. The half-open band spans 80–160 Hz.
Use the chosen track's `pre:TRACK` tap for its source mix or `master` for
the audible mix. Here the project has an audio track named `audio`.

```json
{
  "window": 2048,
  "hop": 512,
  "bands": [{"name": "kick", "low_hz": 80, "high_hz": 160}]
}
```

```sh
freej edit analyze rough.yaml --tap pre:audio --settings analysis-settings.json --cache fft-cache --json > analysis.json
```

Inspect the band's values and timing. Add a Brightness placement with ID
`grade` and no explicit `p1` keys. Add this reaction to the project, using
the same tap and settings. Adjust the gain from the measured band values.

```yaml
audio_reactions:
  - id: kick-grade
    target: {kind: effect, id: grade, parameter: p1}
    tap: "pre:audio"
    feature: "band:kick"
    analysis:
      window: 2048
      hop: 512
      bands:
        - {name: kick, low_hz: 80, high_hz: 160}
    bias: 0.5
    gain: 1.0
    min: 0.5
    max: 0.8
    attack: {num: 1, den: 100}
    release: {num: 1, den: 8}
```

Run `freej edit validate PROJECT`, then compare a quiet and a strong frame
with `freej edit explain PROJECT --frame N`. Check the raw and smoothed
values against the selected tap and effect. Review the matching frames with
`swatch` and play the interval to judge the timing. Saved reactions can
target numeric filter parameters and supported clip or title properties.
Use keys for a saved mixer or a live signal for a Picture mixer. See
[filter placement and soundtrack automation](automation.md) for the full
saved recipe and [file analysis](../guide/editor.md#file-analysis-and-reproducible-audio-controls)
for the analyzer's units and limits.
