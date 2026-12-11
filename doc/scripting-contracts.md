# FreeJ scripting contracts

## Writing a show

Both Linux profiles use SpiderMonkey from Firefox Release 161.0.1. Show files
and commands submitted through the native API can use `let` and `const`,
destructuring, arrow functions, template literals, optional chaining, nullish coalescing,
`BigInt`, `Intl` and Promises. FreeJ supplies the host functions and
objects. Browser and Node APIs such as `document`, `fetch`, `setTimeout`,
`require` and `process` are outside the embedding. Show files are classic
scripts; load shared definitions with `include(path)`.

Use `freej -j show.js` or pass a positional `.js` file. FreeJ evaluates
`include` in the current realm, looking first
from the working directory and then in its compiled script library.
`GeometryLayer`, `ImageLayer`, `Layer` and `Screen` expose the scene.
Configure it with `add_layer`, `set_fps`, `set_clear_all`, `run` and
`quit`. Layer dimensions and coordinates are numeric properties. Check
`freej -v` and the selected package's capabilities for optional effects,
controllers, audio and capture. The two profiles select their established
frei0r providers. [Native profiles](native-profiles.md)

The [modern example](../scripts/javascript/examples/modern-show.js) draws
and moves a panel over 24 frames, then prints `Modern show rendered 24
frames` from its Promise reaction. Run it from a checkout using the binary from
either profile:

```bash
SDL_VIDEODRIVER=dummy freej -c -D 1 -s 80x60 -j scripts/javascript/examples/modern-show.js
```

Set `freej` on PATH and, for the compatibility build, keep the configured
runtime libraries on the loader path. Omit `SDL_VIDEODRIVER=dummy` to
view the scene on a supported display. FreeJ's scripted startup quit
returns process status 1. In a release package the same file is under
`share/doc/freej/scripts/javascript/examples/modern-show.js`.

For a live music response, call `audio.fft()` once per update and then
`const bands = audio.get_harmonics()`. The array contains independent copies
of the 16 values returned by `audio.get_harmonic(i)` for indices 0 through 15.
Reading it preserves the current smoothing state.

### BeatSource

In the native audio runtime, `new BeatSource(audioJack)` enables beat analysis
on that collector. `new BeatSource(path, stream[, tempo[, fixed]])` prepares
a local file synchronously, using the zero-based container stream index.
File preparation works without an audio server. It averages channels, keeps
source timestamp gaps as silence and supports up to 30 minutes at one sample
rate and 8192 confirmed beats.

`source.onBeat(fn)`, `source.onTempoChange(fn)` and `source.onOnset(fn)`
return numeric subscription IDs. `source.unsubscribe(id)` removes one
subscription and returns whether it existed. Each live frame (including
`run(0)`) drains pending notifications in sample order on the script owner
thread before rendering. An explicit `source.dispatch()` drains the same
cursor. A blocked frame can deliver several events at once. Removing a
subscription takes effect immediately, even from another callback. A thrown
callback is reported and delivery continues. Show unload, reset and capture
generation changes suppress further callbacks from the retired show or input.
`getBeatState()` reads state without delivering callbacks. Within a callback
it returns the same frozen snapshot passed to that callback.

| Snapshot field | Meaning |
|---|---|
| `type`, `clock` | `state`, `onset`, `beat` or `tempo`, on the `capture` or `file` clock. |
| `sampleRate`, `frame`, `time` | Hz, source frame and seconds (`frame / sampleRate`). An event carries the analyzed hop's timestamp. A live poll uses the exclusive consumed input cursor. Capture uses the expanded device frame clock within its generation. File frame zero is the first decoded sample after codec discard. Add `mediaOrigin` seconds to obtain its media presentation timestamp. A placed sequence clip also requires its in-point and sequence offset. |
| `status`, `generation` | `warming` during acquisition or after a missed beat, `tracking` with a confirmed estimate, `disconnected` or `disabled`. A live discontinuity starts a fresh generation. |
| `dispatchTime` | For a live notification, the exclusive consumed capture cursor in seconds sampled at the start of this dispatch batch. Subtract `time` to measure analysis and scheduling delay on the source clock. Actual pixel presentation follows the callback. Other snapshots report `null`. |
| `eventCount`, `beatCount` | Ordered notification sequence and confirmed beat count. Simultaneous events share the hop's beat count and dispatch in onset, beat, tempo order. |
| `droppedInputFrames`, `droppedEvents` | Known live capture loss and notifications this source missed at its last dispatch. The live reader retains the most recent 128 event-bearing hops. |
| `bpm`, `interval`, `lastBeat`, `nextBeat`, `phase` | Local estimated beats per minute, period in seconds, confirmed timestamp, predicted next timestamp, and elapsed fraction of the period in `[0, 1)`. The prediction and phase extrapolate from the last confirmed beat. |
| `onsetStrength`, `score` | Mean positive change in FFT magnitude and raw BTrack cumulative score at the analyzed hop. Both depend on signal energy. The score has no probability calibration. |
| `indexKey` | File index identity, including selected stream, decoded PCM and preparation tempo settings. |

Unknown clock or analysis values are `null`. Silence can report zero flux.
An independent onset requires flux to cross above `1e-5` and at least 50 ms
since the previous onset. Beat confirmation uses BTrack predictions supported
by spectral activity. Tempo notifications fire on acquisition and when a
confirmed estimate differs by at least 2 BPM from the last announced value.

`setTempo(bpm)` seeds live tracking, `fixTempo(bpm)` fixes BTrack's tempo
prior, and `releaseTempo()` releases it. The analysis thread applies queued
controls in order at the next PCM block. BPM must be a finite positive
number. Values are doubled or halved into the inclusive 80–160 BPM range.
Estimates remain quantized to analysis hops. For files, supply a hint as the
third constructor argument or add `true` as the fourth argument to fix the
prior. Prepare another source to change these settings.

#### Following a file transport

A file source starts paused at frame zero. The show supplies its playhead in
seconds measured from the first decoded sample in the selected stream.
For an edit with a placed clip, use
`sourceInPoint + sequenceTime - clipPlacement - mediaOrigin`, where the
in-point is a media presentation timestamp. An unplaced file playing from
its first sample starts at zero even if its `mediaOrigin` is nonzero.

| File method | Effect |
|---|---|
| `stateAt(t)` | Read a frozen snapshot at the requested sample. |
| `eventsBetween(start, end)` | Read an ordered array of frozen notifications in `(start, end]`. The starting sample is excluded and the ending sample is included. Equal endpoints return an empty array. Both query methods leave the playhead and subscribers untouched. |
| `advanceTo(t)` | Move forward and call subscribers once for every crossed notification, in order. Return the new state. Repeating the current position keeps the source paused. |
| `seek(t)` | Move in either direction, update state immediately and rebase subscriptions without dispatch. To replay a loop, seek to its start and advance again. An event exactly on the seek target is already reflected in state. |

Pass finite nonnegative seconds or an exact rational such as
`{num: frame, den: sampleRate}`, using safe integers and a positive
denominator. Positions resolve to the sample at or immediately before the
requested time. A backward advance or reversed sample range raises an error.
`duration` is the exclusive end in seconds. Positions at or beyond it give
`eof: true`, status `ended` and unavailable tempo and phase. A forward
advance to EOF delivers the final interval once. The file's immutable
generation and index sequence numbers repeat when replaying the same passage.

Use the same handler for a file or live source. Perform file transport
changes outside that source's own callback. A callback can query the index
and edit subscriptions. Render updates and elapsed wall time alone leave the
file playhead in place.

```js
const beat = new BeatSource("music.wav", 0);
const lamp = new GeometryLayer(8, 8);
add_layer(lamp);
lamp.start();
beat.onBeat(event => lamp.draw(g => g.clear(event.beatCount % 2 ? 0xffaa33ff : 0x112244ff)));
beat.seek({num: 5, den: 1});        // start five seconds into the recording
beat.advanceTo({num: 126, den: 25}); // the next 25 fps transport position
```

### Retained SVG artwork

Use `new SVGLayer(width, height)` or `new LunaSvgLayer(width, height)` in
builds with LunaSVG. Open an SVG once, keep its named group or element handles,
and set an absolute pose for each frame. The bundled bolt and washer show is
under `examples/svg` in the static package and `share/doc/freej/examples/svg`
under a CMake install prefix. From that directory, run
`freej -s 320x192 -j bolt-washer.js` with that build on PATH.

The installed documentation includes the complete API in
`skills/freej/references/svg.md` alongside this file. It covers IDs, anonymous
elements, transforms, paint, bounds, and picking.

### Native PDF slides

Builds advertising the optional `pdf` capability provide `new PDFLayer(width,
height)` for local read-only decks. `open(path)` returns true after page 1 has
been rendered and published; `close()` joins its workers and clears the deck.
The layer inherits the ordinary attach, start, stop, placement, opacity and
filter APIs. A failed open preserves the previous document and reports a script
error identifying a missing, malformed or password-required file.

`pageCount` and `readyPage` are read-only. Assign a one-based integer to `page`
for a live request: `page` reports the latest request while `readyPage` reports
the latest rendered source page. A cold request leaves the previous frame
available; the running producer publishes ready pixels on its next feed.
Call `setPageSync(n)` for deterministic frame callbacks or export: it returns
true after publishing exactly that selected filtered frame through the ordinary
layer frame store, including when the producer is stopped. Fractional,
nonfinite, non-number and out-of-range values raise script errors.

PDF rendering belongs to the native compatibility profile when enabled. The
PDF-off build and separate browser/WASI scene runtime have no PDF constructor;
the initial strict-static profile still rejects PDF until its archive closure
is qualified. PDF document JavaScript, editing and browser PDF rendering are
outside this interface.

### GeometryLayer contours

| Method | Points | Drawing |
| --- | --- | --- |
| `polyline(points[, color])` | 2 to 1024 | Consecutive segments form an open stroke. |
| `polygon(points[, color])` | 3 to 1024 | A final segment closes the outline from the last point to the first. |
| `polygon_fill(points[, color])` | 3 to 1024 | Fills the closed polygon. |
| `bezier(points, steps[, color])` | 3 to 16 | Connects samples of one open Bézier curve using the supplied points as controls. |

Supply a dense array of two-element `[x, y]` arrays. Every entry must be an
own data property. Coordinates are finite integers from −32768 to 32767 in
layer-local pixels. The origin is at the top left, with x increasing right
and y increasing down. Points may fall outside the canvas. The rasterizer
clips drawing to the layer surface.

The optional numeric color uses packed `0xRRGGBBAA` after JavaScript's
unsigned 32-bit conversion. For example, `0xe23344ff` draws opaque red.
Omit it to use the current layer color.

For `bezier`, `steps` must be an integer from 2 to 4096. With `n` points,
`(n * steps + 1) * n * n` must be at most 1,048,576. The native sampler
draws from the first control point to the last, including both endpoints
when they are within the layer. The intermediate pixels follow the sampled
curve and pixel rounding. The points define one curve of degree `n - 1`.

Argument errors throw a catchable JavaScript error before changing any
pixels. A native drawing failure also raises a script error.

### GeometryLayer and VectorLayer distance paths

`layer.path()` makes an empty path that can be reused across frames and
passed between GeometryLayer and VectorLayer. GeometryLayer also supports
paths in builds without Cairo.
The path methods `moveTo(x, y)`, `lineTo(x, y)`,
`bezierCurveTo(c1x, c1y, c2x, c2y, x, y)`, and `closePath()` return the
path. Use `moveTo` before the first line or cubic. Each move starts a new
subpath without adding distance. Closing adds the straight edge back to its
anchor and leaves the pen there. Closing an empty path is a no-op.

Path coordinates are finite numbers in [−32768, 32767] in layer-local
pixels and can have fractional parts. `path.length()` reports the total
measured distance in pixels. `path.pointAt(p)` returns a fresh `[x, y]` pair
at fraction `p` of that distance. Progress
must be finite and is clamped to [0, 1]. Zero-length segments and moves
consume no distance. A path with no drawn segments returns its latest
anchor, or `null` if it is empty. On paths with distance, the exact break
between disjoint subpaths returns the preceding endpoint. Position zero
starts at the first positive-length segment and position one reaches the
last, regardless of unused anchors.

`layer.stroke(path[, options])` draws the same measured prefix. The
optional fields are `end` (defaults to 1, with the same progress rules),
`color` (packed numeric `0xRRGGBBAA`, defaults to the current layer color),
and `offset` (a dense two-element array, defaults to `[0, 0]`). Offset
coordinates have the same limits as path coordinates. The translated prefix
must also fit the same range. GeometryLayer rounds each translated
endpoint to the nearest pixel, with half values rounded away from zero,
then clips to the canvas. For an in-bounds positive reveal tip, this
paints the nearest pixel to `pointAt(end) + offset`. VectorLayer keeps
fractional coordinates and uses Cairo antialiasing, stroke width, cap,
and the current transform. Its reusable stroke keeps the current
`beginPath()` drawing and the layer color available for later use.
Zero progress and paths without any positive length paint nothing.
Stroke adds marks to the current canvas. Clear the layer before redrawing
to scrub backward.

Cubics are approximated by straight segments at subpixel precision. The
measured segments and their cumulative distances are retained as the path
is extended, so sampling and stroke use the same approximation on each
frame. A path holds up to 65,536 measured segments. An invalid argument or a
cubic exceeding the flattening budget raises a catchable error before
changing the path or canvas.

```javascript
const route = layer.path().moveTo(10, 10).lineTo(40, 10).lineTo(40, 20);
layer.stroke(route, {end: 0.5});
const tip = route.pointAt(0.5); // [30, 10]
```

On VectorLayer, `clear([color])` replaces the canvas, including alpha.
Use `clear(0)` for a transparent background. `color(packed)` and
`color(r, g, b[, a])` set the current ink. `circle_fill(x, y, radius[, color])`
draws a filled circle using the current transform and supports fractional
coordinates. The optional packed color on either drawing call applies to that
call only.

```javascript
const layer = new VectorLayer(320, 180);
const route = layer.path().moveTo(20, 100)
    .bezierCurveTo(85, 10, 230, 160, 300, 70);
layer.lineWidth = 3;
layer.lineCap = "round";
function reveal(distanceInPixels) {
    const end = distanceInPixels / route.length();
    const [x, y] = route.pointAt(end);
    layer.clear(0);
    layer.stroke(route, {end, color: 0x5080e0ff});
    layer.circle_fill(x, y, 4, 0xffaa44ff);
}
```

### GeometryLayer drawing transactions

`layer.draw(g => { ... })` publishes a group of marks together. Use an
explicit clear for a replacement drawing. Omit it to paint over the
existing pixels, including their alpha. Each mark keeps the ink,
coordinates and path prefix supplied when you call its method.

```javascript
const stem = layer.path().moveTo(3, 10).lineTo(18, 3);
layer.draw(g => {
    g.clear(0);                         // transparent black
    g.stroke(stem, {color: 0x224466ff});
    g.circle_fill(18, 3, 2, 0xffaa44ff);
});
```

| Target method | Arguments |
| --- | --- |
| `g.clear(color)` | Replace every pixel with this packed color, including alpha. |
| `g.pixel(x, y[, color])` | Mark one pixel. |
| `g.line(x1, y1, x2, y2[, color])` | Draw a clipped line between the endpoints. |
| `g.circle_fill(x, y, radius[, color])` | Fill a circle centered at `[x, y]` with a nonnegative integer radius up to 32767. |
| `g.polyline(points[, color])` | Draw an open contour of 2 to 1024 dense coordinate pairs. |
| `g.stroke(path[, options])` | Draw a measured prefix using the distance-path rules for `end`, `offset` and `color`. |

Pixel coordinates are signed 16-bit integers. Colors use the contours'
numeric `0xRRGGBBAA` convention. An omitted color uses the layer ink at
entry. The callback leaves that ink intact. One drawing holds up to
65,536 raster marks. A clear, pixel, line or circle uses one mark. A
polyline or path prefix uses one per painted segment. The layer lazily
allocates and reuses a second canvas of the same size for publication.

The target expires when the callback returns or throws. Use it only
synchronously. Returning a Promise (including from an async function) or
an object with a callable `then` raises an error and discards the drawing.
A thrown callback or property-access exception propagates to the caller.
Invalid target commands, a nested `draw` on this layer, and direct calls
to its ink or drawing methods reject the entire batch, even when the
callback catches the command error. A native raster failure also leaves
the previous pixels intact. The next batch or immediate drawing call can
proceed normally. The transaction covers this canvas and its drawing
ink. Scripts retain ownership of other effects, including path edits,
layer placement and drawings on other layers.

`draw()` makes the completed canvas available to the layer worker. The
worker samples it at the layer's frame rate and the mixer presents its
latest frame on a host tick. Multiple successful draws between samples
can appear as one frame. Use the show's frame callback to advance a
reveal and call `draw()` there to group that frame's marks.

### Standalone geometry cues

`layer.exportCue(relativePath, JSONtext)` validates a resolved version-1
geometry cue and atomically publishes a new file, returning its lowercase
SHA-256 string. It rejects existing output. Both host cue methods use canonical
paths relative to the current project directory, without dot components or
symlink traversal. `layer.cueFrame(relativePath, SHA256, frame, layerIndex)`
loads pinned data, validates the whole cue and publishes the selected drawing
on a matching canvas. A rejected request leaves that layer intact. Like other
canvas writes, `cueFrame` cannot run within this layer's `draw` callback.

The saved data supports clear, measured stroke and filled circle commands,
straight packed RGBA, ordered layers, rational cadence, seed and explicitly
captured numeric controls. Every frame/layer begins with clear. Replay uses
the live path flattener and drawing rasterizer; it never enters JavaScript or
reads devices. The [editor manual](editor.md#save-a-standalone-geometry-cue)
describes the shipped fingerprint export mode and bounded schema. A version-2
sequence can bind selected layers through `geometry_cues`; screen review and
delivery use the same native drawing evaluator at rational sequence time.

### Promise checkpoints

FreeJ takes a checkpoint after the outer script evaluation and on frame
turns. A checkpoint dequeues up to two FIFO jobs. A reaction queued by a
reaction joins the tail. Longer chains can continue on a later frame.
Nested `run()` calls while a script or reaction is executing can present
frames and dispatch native callbacks. They leave the next Promise
checkpoint to the outer caller. FreeJ enters each reaction's own realm
and discards jobs that belong to a retiring show. Use synchronous
evaluation or arrange a frame turn when work needs to progress after the
current checkpoint.

### Observable differences from the bundled engine

The console and each top-level show have separate global state and
share the managed engine. The console retains definitions until reset.
Tests exercise native and script argument handling, recovery after
malformed files, and continued input dispatch after a callback throws.
`use()` reports a catchable failure for script-object creation. Use
`include()` for shared code. The JS `gc()` compatibility function
is a stub. Direct native JSAPI clients use C++20 and the owner callback
described in the [embedding notes](spidermonkey-port.md).

## Historical baseline inventory

Baseline: `df22700f1d1731a7224f61d9cb5bfaf4918e5f3f` (2026-12-03),
bundled SpiderMonkey, Linux compatibility and static Release profiles. This
inventory separates assertions in existing fixtures from paths that still need
coverage. The baseline descriptions below keep their original engine and
fixture context.

The registration sources are `src/jsparser.cpp` (`init_class`),
`src/context_js.cpp` (`global_functions`), and `src/include/jsparser_data.h`;
individual `src/*_js.cpp` tables define methods and properties. There are 33
registered global names and 24 class registration sites, some conditional.
`scripts/javascript` contains 42 JavaScript files, including libraries.

## Runtime paths and assertions

| Contract / examples | Existing assertion | Gap or next check |
| --- | --- | --- |
| Console evaluation (`JsParser::parse`) | `freej-script-test` evaluates array joining through a real `Context`. Disposable baseline below measures retention. | No interactive state, coercion, result, syntax-error recovery, or multi-context assertion. L1.3 and ownership milestones. |
| CLI file loading, `include` (`tests/image.js`, `tests/movie.js`, `filter_image.js`) | `effect-replay` runs `freej -j automation.js`; `replay.py` loads `video.js`, which includes `scene.js`, and compares two fresh startups. | Isolated HOME/CWD, missing and malformed files, include search/failure and `use` are cheap L1.3 gaps. File inclusion resolves from process CWD, then the compiled documentation-library path, rather than the including file's directory. |
| Screens/layers: `Screen`, `Layer`, `ImageLayer`, `GeometryLayer` (`filter_image.js`, `pan.js`, `star.js`) | `frame-step-test` checks native 3x2 image decoding, memory-screen pixels, coordinates, cropping, presentation ordering and SDL lifecycle. Replay checks 80x60 RGB bytes, selection, hide/show/reorder and reload. | Native assertions do not cover the equivalent JS property/constructor contracts. L1.2: short headless JS scene and stepped frame. |
| Dimensions/position: `w`, `h`, `x`, `y` (`text_scroller.js`) | Baseline probe constructs `GeometryLayer(16,12)`: `layer.w` is numeric 16; `layer.w()` fails with TypeError in both profiles. | `layer_js.cpp` defines numeric properties, not callable accessors. `text_scroller.js` still calls `x()`, `y()`, `w()`; its frame logic needs a finite-input regression in L1.2. Commented background code also uses `w()`/`h()`. |
| `Filter`, `GeneratorLayer`, `Parameter` (`filter_image.js`, `freej_equalizer.js`) | Compatibility `effect-replay` checks isolated dynamic modules and runs 96 JS parameter changes with a live source/filter at quit. Static `frei0r-host-test` checks descriptor and instance lifetimes. `frei0r-host-test.cpp` also checks names, parameter types/readback and frame output. | Static CTest is a native host assertion, not a JS automation assertion. L1.2 needs explicit JS effect identity and frame content in both profiles. |
| `MovieLayer` (`tests/movie.js`, `newaudiotest.js`) | `movie-replay-test` uses the shipped synthetic `movie-av.mov`; decoder and A/V timeline coverage is native. | Not selected in the L1.1 focused run. JS movie construction/loading remains a low-cost candidate if it adds distinct coverage. |
| `TextLayer`, `VectorLayer` (`text_scroller.js`, `vector_test.js`, `processing.js`) | Build-selected registrations. `freej-script-vector-path` checks Cairo path rendering when enabled. | Text requires a usable font. The larger Processing library remains outside this coverage. |
| `Controller`, `TriggerController`, `KeyboardController`, `MouseController` (`keyboard.js`, `mouse.js`) | Replay uses trigger callbacks for frame cues; `frame-step-test` checks native input-before-presentation order. | Actual callback effects, order, removal and recoverable errors need targeted JS tests in L1.3. Physical keyboard/mouse input and fullscreen need an interactive rig. |
| `OscController` (`osc_test.js`) | `replay.py` checks ready handshake, empty/mixed arguments, signed limits, callback FIFO/order, case-insensitive paths, wrong-type/unknown-path diagnostics; lifecycle cases send 128 packets and check stop/restart, self-removal, reset and quit. Optional `osc-example` invokes the shipped handler. | Loopback needs UDP sockets; `osc-example` needs free port 9696. Compatibility CI runs the observer fixture; static has no equivalent OSC replay. Multi-context callback ownership remains a later milestone. |
| `AudioJack`, `VideoEncoder` (`freej_equalizer.js`, `record.js`, `stream.js`) | Native audio CTests and compatibility replay observe synthetic PipeWire PCM and FFT bands. `equalizer.py` additionally checks live/injected windows and a recording. `lifetime-test` checks encoder/worker teardown. | These are separate native/CI fixtures, not all CTests or L1.1 runs. Recording/streaming JS contracts need services/codecs; physical audio, A/V sync and latency need a rig. |
| `reset`, show reload and quit | Replay asserts engine-reset diagnostic and return marker, absence of the requested target-file marker, and startup `quit()` status 1. Baseline below counts file-open/reset cycles. | Calling JS reset while evaluating a show or inside arbitrary callbacks needs bounded subprocesses; do not make a crash an expected contract. Show isolation and lifetime belong to later milestones. |
| `CamLayer`, `XGrabLayer` (`error_test.js`, `xgrab_example.js`) | Registrations are build-dependent capabilities; no JS runtime assertion here. | XGrab needs X11 content; camera/V4L2 needs a device. Pixel correctness, permission errors and physical capture remain explicit gaps. |
| `JoystickController`, `MidiController`, `ViMoController`, `WiiController` (`joystick.js`, `midi.js`, `vimo.js`, `wiimote.js`) | No current device-free JS assertions. MIDI/Wii registrations are conditional. | Physical device rigs; constructor/argument errors could be isolated later. `FlashLayer` is conditional and disabled in these profiles. |

The compatibility `native-ci-coverage.py` summary still says OSC callbacks fail,
but its current `replay.py` default branch asserts successful callback values
and lifecycle handling. Use those assertions as the coverage source; the
`--expect-legacy-osc` branch characterizes the historical binary. No fresh
installed replay or hosted CI run is claimed by this inventory.

## Remaining registered globals

This grouping accounts for globals beyond the entry points above. Coverage
means an assertion about behavior, not merely a call in an example.

| Globals | Coverage / explicit gap |
| --- | --- |
| `cafudda`, `run`, `quit`, `pause` | Replay enters the frame loop and quits; native frame test checks paused presentation. Alias equivalence, JS return/coercion and pause transitions are gaps. |
| `add_screen`, `rem_screen`, `add_layer` | Native frame/teardown assertions and replay layer registration exist. JS screen removal and failure return values are gaps. There is no global `rem_layer` registration, although `text_scroller.js` calls it. |
| `set_resolution`, `get_width`, `get_height`, `set_fps`, `set_clear_all`, `unset_clear_all`, `fullscreen` | Replay configures dimensions/fps; native fixtures check frame sizes. JS readback and clear toggles are cheap gaps. Fullscreen needs a display rig. |
| `register_controller`, `rem_controller`, `register_encoder` | OSC lifecycle and native lifetime tests cover related registry behavior. Trigger/controller JS effects and multi-context ownership remain gaps; encoder registration lacks a dedicated JS assertion. |
| `include`, `use`, `reset`, `gc` | Include/reset replay assertions above. `use` has an uninitialized local `scriptObject` in the current implementation: isolate before exercising it. The registered `gc` native stub returns `JS_TRUE` without collecting; do not infer reclamation from it. |
| `debug`, `set_debug`, `echo`, `echo_func`, `list_filters` | Fixtures use diagnostics/markers and effect enumeration. Formatting, argument/coercion failures and return values lack dedicated assertions. |
| `rand`, `srand`, `strstr`, `scandir`, `read_file`, `file_to_strings` | Examples use helpers; no focused assertion. Finite `file_to_strings` input supports L1.2; deterministic random/file/error semantics remain gaps. |
| `exec` | No assertion; starts an external process. Excluded from the small device-free baseline. |

## Native command evaluation and show files

`Context::parse_js_cmd` and `JsParser::parse` share one lazily created
realm per engine, called the console realm in the implementation. A command
returns 1 for successful evaluation
and 0 for an error. Syntax errors leave the realm available. On an
uncaught exception, changes to JavaScript globals completed before the
throw remain in place, and the engine releases the controller listeners
and OSC receivers attached by that command.

Each top-level file open creates an independent realm. `include` executes
in the caller's realm, and the legacy `use` failure path adds no realm.
Calling `Context::reset` discards both the console and all loaded shows
after active evaluations and controller dispatch return. A reset requested
by a callback inside `run()` releases controllers at the end of that poll
so the calling script can rebind their ports. The next console command starts
with fresh globals.

The native compatibility realm and its aliases remain valid until engine
teardown. Use `JsParser::with_owner` for direct JSAPI calls and for the
lifetime of native roots. A native caller may submit synchronous console
commands on a different thread and resume the same console afterward.
`JsParser::runtime_count` includes the compatibility realm, the console
when allocated, and each live top-level file realm. The threading and
shutdown contract is described in [the native port notes](spidermonkey-port.md#calling-freej-from-native-threads).

### Unload one show

Use the console's `open_show("path/to/show.js")` to obtain a numeric show
ID, then pass that ID to `unload_show(id)`. A failed open returns 0. Every
successful load gets a distinct ID, including repeated opens of the same
file. A show can obtain its own ID with `show_id()` and call
`unload_show(show_id())` from its callback. An included file sees its
caller's ID. The console and native compatibility realm use ID 0.

Native callers use `JsParser::open_show(path)` and
`JsParser::unload_show(id)` synchronously from native threads. `JsParser::open` and `Context::open_script` still return 1 for a
successful evaluation and 0 for an error. A successful evaluation can
return an already-retired ID if the script unloaded itself or requested
reset while loading.

`unload_show` returns true for the first accepted request and false for
an unknown, already-requested, or retired ID. The running callback can
finish. Subsequent callbacks from that show are skipped, and FreeJ releases
its listeners, OSC sockets, and encoder registrations at the next safe
boundary. Script-created layers stay attached while a surviving realm has
a wrapper for them. That wrapper belongs to the surviving realm, and the
last realm to release the layer stops and detaches it. An audio collector
releases its analysis input when its realm and attached layer references are
gone. Shared viewports, controller objects, and the PipeWire graph can serve
the remaining shows.

## Repeatable retention baseline

The historical disposable native consumer calls the same parser as the console, rather
than a standalone SpiderMonkey shell. It uses `runtimes.len()` (successful
script runtimes, excluding the separate global runtime), `steady_clock`, an
isolated HOME, SDL dummy and a 30-second process timeout:

1. Construct one `Context`; record its initial script-runtime count.
2. Call `parse("var console_value = 7;")` 100 times, require success, record
   count and elapsed microseconds; call `Context::reset()` and count again.
3. Twenty times: `open` a file containing `var inventory_show = 1;`, record
   peak count, call `Context::reset()`, require zero retained runtimes.
4. Evaluate numeric `layer.w` and then the historic `layer.w()` in separate
   parses; require success followed by failure. Reset before process teardown.

| Profile | Initial / after 100 parses / after reset | Parse time (100) | Twenty file-open/reset cycles: peak / final | Cycle time (20) |
| --- | --- | --- | --- | --- |
| Compatibility | 0 / 100 / 0 | 20,971 us | 1 / 0 | 3,557 us |
| Static | 0 / 100 / 0 | 19,764 us | 1 / 0 | 3,423 us |

These single observations characterize retention and rerunnable input order,
not performance thresholds or leak proofs. Source, exact compiler/link commands,
binary identities, timestamps and full output are retained in the supervision
evidence directory for the L4 comparison. Each probe reuses the configured
`freej-script-test` include/link closure and ccache compile command. The static
probe needed temporary linker output on `/tmp` because the workspace had less
free space than its approximately 50 MiB executable; that temporary executable
was removed after recording its digest and output. Production builds were reused.

## Historical focused verification

Both cached builds point at this source checkout, use GCC 12, retain their
pinned SDK paths and reported no build work. Run in the selected profile's
library environment with an isolated HOME and `SDL_VIDEODRIVER=dummy`:

```sh
ctest --test-dir "$build" -N \
  -R '^(freej-script-test|frame-step-test|lifetime-test|effect-replay|frei0r-host-test)$'
ctest --test-dir "$build" --output-on-failure --output-junit "$result" \
  -R '^(freej-script-test|frame-step-test|lifetime-test|effect-replay|frei0r-host-test)$'
```

Compatibility executed `frame-step-test`, `lifetime-test`, `freej-script-test`,
`effect-replay`: 4 passed, 0 failed, 0 skipped. The effect wrapper builds its
isolated fixture modules with the configured compiler. Static executed the
first three plus `frei0r-host-test`: 4 passed, 0 failed, 0 skipped; its fixture
is compiled into the host. The full CTest suites and installed replay gates
remain required at L1 review; focused evidence does not establish those gates.

## Scene and shipped-scroller assertions added in L1.2

`freej-script-scene` uses the real FreeJ registrations in its initialized host
global. JavaScript opens a generated two-pixel image, checks numeric dimensions,
sets position, looks up a named fixture effect and attaches it before registering
the layer. The native fixture drains the layer's deferred position queue, checks
JS position readback and native effect identity, then steps one software frame.
It compares all 20 pixels, including the two known green-inverted image pixels
at offset (1,2), and requires exactly one presentation. The deterministic filter
uses the same `Filter`/`FilterInstance` path as the existing frame-step fixture;
profile-specific frei0r discovery and descriptor tests remain separate gates.

`freej-script-scroller` evaluates the shipped `text_scroller.js` unchanged from
disk with two words in `test.txt`. It waits at most three seconds for each real
TextLayer worker to publish a frame, stops it, and drains deferred position jobs
before checking readback. It invokes the example's `frame` function directly,
asserts a two-pixel move, removes the first word, admits and renders the final
word, drains the queue and verifies an idle call after completion. Reloading the
example with an empty file must create no layer. Native screen-layer counts
confirm both removals. This characterizes the frame function's logic; it does
not establish TriggerController dispatch or event timing.

The example now uses numeric `x`, `y`, `w`, `h` and `fps` properties, the existing
`Screen.rem_layer` method, and bounded word/queue indexing. It lets the final
word leave the screen before disabling its frame function. These changes cover
demonstrated API drift and the finite-input paths above.

Both CTests have a 20-second process timeout and require no physical device.
The scene always runs. The scroller reports CTest skip code 77 when TextLayer is
not compiled or Fontconfig cannot supply a usable `sans` font; a font is a real
prerequisite, not a rendering stub. Both profiles passed all six selected CTests
(the two new cases plus the original scripting, frame-step, lifetime and
profile-specific effect cases), with zero failures and zero skips. Full-suite
and installed behavior remain separate gates. The original example is a negative control:
it must fail normally at `lay.set_fps`. A second disposable control changes only
that call to its current property form and must fail at `scroll[i].x()`. Neither
control treats a crash, timeout or missing font as a successful regression check.

During verification the old compatibility/static build directories disappeared
outside the executor's actions. The pinned SDK inputs remained available; fresh
serial builds were configured under the current evidence directory with the
same compiler families, profile selections and optional backends. L1.1 evidence
and measurements are retained separately. No reference frame files were changed.

## Entrypoints, callback dispatch and error recovery added in L1.3

The focused selection now has nine CTests per profile: the six L1.2 cases plus
`freej-script-entrypoints`, `freej-script-callbacks` and `freej-script-cli`.
Both profiles passed all nine with zero skips. The CLI wrapper contains five
isolated scenarios; each has its own HOME and working directory, a five-second
subprocess timeout, expected markers in exact order and required diagnostics.
These are pre-refactor observations; deliberate contract changes in the owning
milestone must update the corresponding characterization assertions.

| Path | Fresh assertion / observation |
| --- | --- |
| Console and native file entrypoints | `Context::parse_js_cmd` returns 1 for successful evaluation of both `0` and `false`, and 0 for syntax/throw errors. A later valid evaluation succeeds. `JsParser::open` returns 1 on success, not a line count; a missing file returns 0, after which console evaluation still works. Successive console evaluations and successive files currently use separate globals. |
| Native argument conversions | Real GeometryLayers at `(2.9,-1.9)` end at `(3,-2)` after draining position jobs: the bundled `JS_ValueToInt32` rounds. String and boolean position arguments produce diagnostics and zero coordinates. This is native adapter behavior, not ordinary JavaScript numeric coercion. |
| CLI file and relative include | A file under `nested/` includes the helper in process CWD, shares its variable, and checks ordered begin/include/loaded markers. A conflicting helper beside the main file is not selected. Startup `quit()` returns to JavaScript; the following marker executes and the CLI exits 1. |
| Recoverable loader errors | An included syntax error, missing include and missing `use` file are followed by construction and numeric dimension checks on a real GeometryLayer. Missing `use` throws a catchable error. Include failures report the affected file and continue; the included syntax error's full cause is currently hidden by generic include diagnostics. |
| Native callback effect and order | A console-loaded script creates two TriggerController listeners. Two public `Context::cafudda(0)` frame ticks dispatch them FIFO. The second listener writes the accumulated trace into a native layer name, checked after each tick: `first,second,first,second`. This exercises native dispatch rather than directly calling the JS frame function. |
| CLI callback failure and recovery | The first trigger invocation throws deliberately; the second invocation reaches a recovery marker and quits. Exact marker order and the callback diagnostic are asserted. |
| Reset from a loaded-show callback | After the CLI startup file has returned, its trigger calls reset, checks the true return value, records a post-reset marker, calls quit and records a post-quit marker. Engine-reset diagnostics and ordering are asserted; the CLI exits 1. This does not claim that every reset/reload ownership path is safe. |
| Compatibility OSC replay | The existing `replay.py --case osc` passed using a freshly compiled observer and the pinned dynamic effect fixture. Its one reported check includes typed callback values/order and the four 128-packet lifecycle scenarios: stop/restart, self-removal, reset and quit. Static cannot use this preload observer; its native Trigger and CLI callback checks above run without a preload. |

### Preserved loader defects and residual gaps

Separate disposable CLI probes, with core dumps disabled and two- or three-second bounds,
record the following pre-existing failures for the loader/show-lifetime work:

- A top-level syntax error reports `SyntaxError` and its file/line but the CLI
  ignores the failed load and remains in its main loop until the probe terminates
  it. This is a gap, not an expected passing hang test.
- `use` on an existing valid file currently raises `Can't create script` in both
  profiles. Catching it allows a marker and clean scripted quit; leaving it
  uncaught exposes the same failed-load keepalive behavior. The implementation's
  uninitialized `scriptObject` is unsafe. No successful compiled-script reuse is
  claimed, and no crash is encoded as its contract.
- A missing CLI `-j` file reports the filename and fatal-error diagnostic but
  exits 0. The bounded regression checks both diagnostics as well as that legacy
  status; a zero exit alone would not demonstrate correct loading.

The remaining matrix gaps are explicit: random/string helpers and file-helper
edge cases lack a specified contract in this loader/callback pass; they are not
inferred from successful example parsing. General JS screen removal, encoder
registration, vector/Processing rendering and library-wide example coverage
remain separate integration cases. Multi-context ownership and persistent
interactive/show lifetime are the later milestones. `exec` remains excluded
because it launches external programs. Display, capture and physical-controller
checks retain their rig requirements; audio/recording fixtures retain their
separate PipeWire and codec prerequisites. No full-suite or installed-replay pass
is claimed at this boundary.

## Coverage after callback ownership and show isolation

The tables revisit the baseline rows above. The middle column records what
was already exercised when L4 started at `f4b12caa`. Both Linux profiles run
the new headless cases with their own frei0r providers.

| Runtime contract | Covered through L3 | L4 evidence and remaining limits |
| --- | --- | --- |
| Console evaluation | L1 checked result status and recovery. L2 checked owner isolation and retry. L3 checked persistent globals, rollback of newly attached listeners, and reset. | `freej-script-show-recovery` interleaves failing and successful show loads with two live consoles and checks both after resets. |
| CLI file loading and `include` | L1 checked relative search, a missing include, included syntax errors and CLI diagnostics. L3 checked show identity in an include and cleanup after top-level failure. | The recovery case checks two include levels, continued execution after a missing file, syntax error and throw, then top-level failure and retry of the same script. Compiled-library fallback needs a fixture installed beneath the configured prefix. |
| Screens and layers | L1 exercised construction, properties and a stepped frame. L2 checked per-owner viewports and registries. L3 checked borrowed layer lifetime. | The recovery case checks layer retirement after failure and on explicit unload through repeated resets, then exercises each creation/destruction order. X11 or OpenGL presentation requires its display/backend. |
| Dimensions and position | L1 checked numeric geometry, native conversion boundaries and scroller movement. L2 checked viewport selection per owner. | Existing assertions cover these paths. JS resolution and dimension readback after invalid arguments would be a small separate screen-adapter case. |
| Filters, generators and parameters | L1 checked JS attachment of a fixture filter, dynamic parameter automation and native static instance output. L2 checked per-owner registry selection. | `freej-script-effect-lifecycle` checks source and filter instances created by a show, known pixels before and after the filter, survivor output after unloading a sibling show, and repeated reset. Compatibility checks ordered construction/destruction of traced directory modules. Static uses built-in onecol0r and Invert0r. The static color input is set by the native fixture. |
| MovieLayer | The baseline inventories native decoder coverage. | The Linux build still lacks the JS movie factory and registration. See [the capability ledger](capabilities.md). A JS movie lifecycle test needs the backend restored. |
| TextLayer and VectorLayer | L1 exercised finite and empty scroller inputs with a real font. | Text scroller skips without TextLayer or a usable font. The VectorLayer path fixture checks Cairo pixels. The Processing API remains outside this coverage. |
| Trigger, keyboard and mouse controllers | L1 checked Trigger FIFO dispatch. L2 checked owner-specific callbacks, native error recovery and dispatch after peer destruction. | `freej-script-dispatch-removal` checks a Trigger callback removing a different controller with a packet already queued for the same poll. The old route works before removal, the pending packet is suppressed, and a replacement route works after the callback throws. Physical input, modifiers and fullscreen need an interactive rig. |
| OscController | L1 checked compatibility UDP replay including self-removal. L2 added UDP loopback in both profiles. L3 tested unload in installed compatibility replay and queued-packet retirement on native reload. | The removal case exercises cross-controller registry traversal and exception recovery in both profiles. It injects packets through the registered native handler to control when they are admitted. UDP delivery is covered by the separate loopback fixture. |
| AudioJack and VideoEncoder | L1 used synthetic PipeWire PCM and native teardown. L3 checked JS encoder registration/unload and a borrowed audio attachment. | The additions use no audio source. Physical capture, recording synchronization, latency and streaming need the audio graph, endpoint or device that supplies those signals. |
| Reset, reload and quit | L1 exercised deferred reset and quit. L3 checked repeated unload with a survivor, exact frames, callbacks, stale IDs and bounded runtime counts. | The recovery case adds failure → retry → unload → reset with a live peer, then destroys either engine before polling and unloading the survivor. It runs three cycles in each of four creation/destruction orders. |
| Camera and XGrab | Registration is conditional. | Pixel values, permission errors, and capture lifetime still need a V4L2 source or X11 drawable. |
| Joystick, MIDI, ViMo and Wii | Registration depends on the selected backend. | Physical event handling needs devices or backend-specific emulators. |

| Global functions | Covered through L3 | L4 evidence and remaining limits |
| --- | --- | --- |
| `cafudda`, `run`, `quit`, `pause` | Native frame and CLI fixtures check stepping, paused presentation, reset from a running callback and quit. | The new removal and recovery cases use native frame ticks. JS alias return values and repeated pause toggles are outside the ownership/unload scenarios. |
| `add_screen`, `rem_screen`, `add_layer` | L1 and L2 used registered screens and layers. L3 tested layer lifetime across an unload. | New layer-release assertions exercise attached viewports through failure, unload and reset. `rem_screen` remains a stub. Layer-removal success is exercised through `Screen.rem_layer`. |
| Resolution, dimension, fps, clear and fullscreen functions | L2 checked valid and invalid `set_fps` arguments and owner isolation. Frame fixtures establish pixel sizes and clear behavior. | New callbacks use fps changes to observe which owner ran. A dedicated two-screen dimension and clear-toggle check remains a cheap gap. Fullscreen needs a display rig. |
| `register_controller`, `rem_controller`, `register_encoder` | OSC self-removal and L3 encoder lifetime checks cover their registries. | The removal case verifies one accepted removal, registry size and replacement dispatch after an exception. Recording output remains a separate codec/graph check. |
| `include`, `use`, `reset`, `gc` | L3 covers failed `use` with an existing file, console reuse and handle invalidation on reset. | Nested failure and retry are covered. Successful compiled-script reuse needs an implementation. The JS `gc` stub supplies no collection assertion. |
| Debug, echo and filter listing | L1 observed markers, diagnostics and effect-list membership. | Formatting and trace-level coercion lack dedicated expected outputs. Provider tests use registered names and check instance identity. |
| Random, string and file helpers | L1 checked finite/empty `file_to_strings` input. L2 checked owner-local RNG state and UTF-8/invalid argument paths for `strstr` and `include`. | New fixture dependencies are ordinary files written by the test. File-helper error and path enumeration contracts would need dedicated input/output cases. |
| `exec` | No assertion. | Launches an external process and needs a controlled child-process contract outside this audit. |

The new CTests are `freej-script-show-recovery`,
`freej-script-dispatch-removal` and `freej-script-effect-lifecycle`.
See `tests/CMakeLists.txt` for their timeouts and the compatibility module
fixture invocation. Their assertions concern local engine behavior. The
installed replays, 24-frame provider comparison, and WebAssembly probe
exercise separate entry points.

## Title design for live scripts

Use `read_file(path, "utf-8")` for JSON containing titles or palette names in
Unicode. The one-argument form keeps the original byte-string behavior.
`resolve_title_style(JSON.stringify(design), JSON.stringify(cue), format)`
returns a JavaScript object with resolved role defaults, format overrides,
cue overrides and palette colors. Format is landscape, portrait or square.
The installed `freej` skill includes `scripts/design_text.js`, which
applies these values to a TextLayer and reports live rendering differences.
