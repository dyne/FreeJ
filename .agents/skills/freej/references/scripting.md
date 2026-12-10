# Script FreeJ

Use `freej -j` for live JavaScript and
[direct `freej edit` commands](edit-cli.md) for saved sequences and video
delivery. Author YAML scores as native sequences and open them with
`freej edit play`. Start with [native cue bindings](edit-cli.md#animate-a-path-in-yaml).
For precomputed artwork from several shows, [export and compose their cues](edit-cli.md#compose-cues-exported-by-javascript).

## Run the installed fader and composites

The [editing guide](../guide/editing-guide.md#play-the-live-examples) runs the
four live shows beside their media. It also runs `save-dip.js` to turn a
recipe into a saved edit. See the [Picture API and clocks](../guide/scripting-picture.md)
and the [shared recipe graphs and controls](../guide/scripting-recipes.md)
when changing an example. Use equal-sized inputs within plugin geometry limits.
Dispose output nodes before their inputs when replacing a show.

## Automate a file edit from Python

Use these helpers for batch authoring, imported timing, or when the user asks
for automation. For a one-off edit or render, run the native CLI directly.

Set `SKILL` to this skill's directory. The starter can assemble a batch
from separate picture and sound assets. It probes the streams, places the
requested excerpts at sequence time zero and validates before saving.
Supply either input on its own for a picture-only or audio-only sequence.

```sh
python3 "$SKILL/scripts/start_sequence.py" rough.json \
  --video interview.mov --video-stream 0 --audio river-bed.wav --audio-stream 0 \
  --duration 3 --fps 25 --size 640 360
```

Add the bundled helper to your script path for this invocation. FREEJ_BIN can point to an extracted FreeJ binary. The standard library is sufficient.

```sh
export PYTHONPATH="$SKILL/scripts${PYTHONPATH:+:$PYTHONPATH}"
python3 -c 'from freej_edit import edit; print(edit("capabilities")["profile"])'
```

Use `edit(command, *args, binary=..., cwd=...)` for [editor reports](../SKILL.md#report-formats-and-patch-recovery) that a Python script needs to parse. Pass arguments as separate strings or paths. The helper requests `--json` and returns the parsed object. Catch `EditError` to inspect `report["error"]` and `returncode`. Keep large analyze and validate reports on disk and extract the fields needed for the decision. Launch `freej edit play PROJECT` directly for interactive review.

For automated timing, compute rational times with Python fractions.Fraction
and generate a sequence or patch as JSON. A score, MIDI event list, external
transcript, or hand-authored beat grid can supply time/value pairs. Convert
each time to project seconds, order and deduplicate keys, and apply the
parameter domain from capabilities. Use imported word alignments with matching
media digest and stream for protected cuts. Then use the
[native delivery workflow](edit-cli.md#render-a-video).

The packaged interview recipe shows an entire edit in Python, including generating titles, dialogue ducking, split/trim patches, music-driven brightness, A/B previews and delivery verification. In the static archive run `python3 examples/interview/interview.py --output review --cache review-cache` from the extracted freej directory. In a source checkout read doc/editor-demo/interview.py. Review the four join windows in contact-sheet.html. A scripted run can measure audio and verify a file; describe a listening judgment only after someone auditions the result.

## Drive a live show with JavaScript

Run a classic SpiderMonkey script with `freej -j show.js`. Build layers, attach them to the screen, start them, then advance frames or register controllers. FreeJ supplies its own host objects. Load helper files with include(path), resolved from the working directory and then the compiled script library. Launch from a known directory when the show uses relative assets. Node modules, browser timers and DOM APIs require a different host.

Prefer VectorLayer for live drawing in a Cairo-enabled build, including
[transparent redraws and saved cues](drawing.md#redraw-and-save-with-vectorlayer)
when the build exposes those APIs.

```javascript
const layer = new VectorLayer(80, 60);
layer.set_color(20, 32, 54, 255);
layer.fillRect(0, 0, 80, 60);
if (!add_layer(layer)) throw new Error("could not attach layer");
layer.start();
set_clear_all();
set_fps(24);
for (let frame = 0; frame < 24; ++frame) {
    layer.set_color(20, 32, 54, 255);
    layer.fillRect(0, 0, 80, 60);
    layer.set_color(90, 215, 170, 255);
    layer.fillRect(20 + frame % 12, 18, 36, 24);
    run();
}
echo("Rendered 24 live frames");
quit();
```

For a headless scene check on SDL3, run `SDL_VIDEODRIVER=dummy freej -c -D 1 -s 80x60 -j show.js` and check its completion message. Scripted startup quit returns status 1. For a video file, build a saved edit using clips, keyframes, or exported cues and run `freej edit render`.

For a seeded VectorLayer drawing, run the
[two-ink print study](drawing.md#worked-two-ink-example).

For live vector drawing, frei0r sources and a clock-driven mixer, run the
[two-layer show](layers.md#run-a-two-layer-show). Its
[live frequency example](layers.md#follow-live-sound) maps a PipeWire FFT band
to the grade. The historic port, image and vertigo filter in
`examples/javascript/freej_equalizer.js` are site-specific.

For shared typography and palette roles, see [Design an edit with Impeccable](design.md).

## Choose live sources and controls

| Need | FreeJ entry point |
| --- | --- |
| Play a movie or add a still | Load a movie with `MovieLayer` and a still with `ImageLayer`. Attach the layer to the target `Screen` and start it. When driving the ordinary live stack, set placement and blit mode on the layer. |
| Use a live camera | Check the build's capture layer and open the device on the host. On Linux, check V4L2 support and the usable device path before scripting the composition. |
| Generate picture or text | Use `GeneratorLayer` for installed frei0r sources, `TextLayer` for text and captions, and `VectorLayer` or `GeometryLayer` for drawn art. See [layers and controls](layers.md). |
| React to keys or an external controller | Register a `KeyboardController`, `MidiController`, or `OscController` supported by the build with `register_controller()`. Rehearse on the intended device or port. The installed JavaScript examples include `keyboard.js`, `midi.js`, and `osc_test.js`. |
| React to live audio | Choose a PipeWire port and use the [live audio controls](layers.md#follow-live-sound) to map audio measurements to a filter or mix. Check the input and gain on the host. |
| Animate parts of an SVG | Load once with `SVGLayer` or `LunaSvgLayer`, find parts by XML ID, and compose their poses each frame. See the [SVG reference and example](svg.md). |

## Record a live performance

Use a build with Ogg/Theora support and check that `VideoEncoder` is available.
Rehearse with `freej edit preview --show show.js --screen`. To capture a take,
run the show directly with `freej -j show.js`. After the first scene frames,
create `new VideoEncoder(50, 64000, 0, 0)` for picture only and pass it to
`register_encoder(encoder)`. Call `encoder.start_filesave("take.ogg")` with a
fresh filename before the performance and `encoder.stop_filesave()` after the
last tick. For sound, set the constructor's audio quality and bitrate
and attach the live collector using `encoder.add_audio(audio)` before registration.
Use `freej edit probe take.ogg --json` to check the captured streams before
using the take as a sequence asset.

To stream a live show with the supported Ogg/Theora and streaming build
features, use the installed `stream.js` example. Configure the destination,
mount, and account for the actual server before starting the encoder.
Call `stop_stream()` when the show ends.
