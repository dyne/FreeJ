# Script FreeJ

## Run the installed fader and composites

From the extracted `freej` root, use the same shipped cards as the
[saved two-shot join](timeline.md#make-a-two-shot-wipe):

```sh
cd examples/transitions
../../bin/freej -c -s 32x16 -j fader.js
../../bin/freej -c -s 32x16 -j dip.js
../../bin/freej -c -s 32x16 -j backdrop.js
../../bin/freej -c -s 32x16 -j print.js
```

Each show ends after 25 frames. Startup `quit()` returns status **1**; success
also requires `FADER_COMPLETE:25 frames A=0 B=1` or
`RECIPE_EXAMPLE_COMPLETE:dipToColor`, `:softBackdrop`, `:duotonePrint` on stdout.
For a headless check prefix each invocation with `SDL_VIDEODRIVER=dummy`.
The saved edit commands return status 0 on success.

`fader.js` includes `../lib/picture.js`, opens `A.png` and `B.png`, waits for
published source frames and renders `Picture.transition(A,B,{style:"wipe-left",
progress:function(){return fader;}})` on the current screen. Change `fader` in
a keyboard, MIDI or OSC callback to hold/reverse the control in `[0,1]`; the
shipped bounded loop sweeps 0→1 over 25 frames. Dispose the output before its
inputs when replacing a show. See the [Picture API and clocks](../guide/scripting-picture.md).

The three wrappers include the installed `picture.js`, `recipes.js` and
`recipe-show.js`. Their explicit `recipeExampleOptions` use these inputs:

| Show / recipe | Available inputs and controls | Inspect |
|---|---|---|
| `dip.js` / `dipToColor` | A.png, B.png; color `[.2,.4,.6]`, progress `.5` | Exact opaque midpoint `(51,102,153)` across the canvas; change progress to 0/1 for A/B. |
| `backdrop.js` / `softBackdrop` | A.png, foreground.png; softness `.05`, dim `.35` | Only background is blurred/dimmed; the sharp central foreground rectangle stays `(230,40,90)`. |
| `print.js` / `duotonePrint` | A.png; ink `[.08,.12,.2]`, paper `[.95,.9,.75]`, contrast `.5` | Luminance maps between ink/paper; use your own full-canvas image to see tonal variation. |

Read the [shared recipe graphs, ranges and saved lowering](../guide/scripting-recipes.md)
offline before changing controls. `PictureRecipes.describe()` lists the same
graph table; `expand`, `build` and `lower` share it. These are explicit
composites of catalog plugins. Missing dependencies fail by exact ID. All
images are 32×16 RGBA; use aligned equal-sized inputs within plugin geometry
limits. The original, reusable live examples also ship in `examples/javascript`.

## Automate a file edit from Python

Add the bundled helper to your script path for this invocation. FREEJ_BIN can point to an extracted FreeJ binary. The standard library is sufficient.

```sh
export PYTHONPATH="$SKILL/scripts${PYTHONPATH:+:$PYTHONPATH}"
python3 -c 'from freej_edit import edit; print(edit("capabilities")["profile"])'
```

Use `edit(command, *args, binary=..., cwd=...)` for [editor commands that accept JSON](../SKILL.md#json-results-and-patch-recovery). Pass arguments as separate strings or paths. The helper supplies `--json` and returns the parsed success object. Catch `EditError` to inspect `report["error"]` and `returncode`. Keep large analyze and validate reports on disk and extract the fields needed for the decision. Launch `freej edit play PROJECT` directly for interactive review. Its window and timing output do not provide the JSON response that the helper expects.

For a custom edit, compute rational times with Python fractions.Fraction, generate a fresh sequence or patch as JSON, validate it, audition a representative interval and render. A score, MIDI event list, external transcript or a hand-authored beat grid can supply time/value pairs. Convert each time to project seconds, order and deduplicate keys, and apply the parameter domain from capabilities. Use imported word alignments with matching media digest and stream for protected cuts. The editor consumes the resulting data. External project scripts execute under the caller's interpreter.

The packaged interview recipe shows an entire edit in Python, including generating titles, dialogue ducking, split/trim patches, music-driven brightness, A/B previews and delivery verification. In the static archive run `python3 examples/interview/interview.py --output review --cache review-cache` from the extracted freej directory. In a source checkout read doc/editor-demo/interview.py. Review the four join windows in contact-sheet.html. A scripted run can measure audio and verify a file; describe a listening judgment only after someone auditions the result.

## Drive a live show with JavaScript

Run a classic SpiderMonkey script with `freej -j show.js`. Build layers, attach them to the screen, start them, then advance frames or register controllers. FreeJ supplies its own host objects. Load helper files with include(path), resolved from the working directory and then the compiled script library. Launch from a known directory when the show uses relative assets. Node modules, browser timers and DOM APIs require a different host.

```javascript
const layer = new GeometryLayer(80, 60);
layer.color(90, 215, 170, 255);
layer.rectangle_fill(20, 18, 60, 42);
if (!add_layer(layer)) throw new Error("could not attach layer");
layer.start();
set_clear_all();
set_fps(24);
for (let frame = 0; frame < 24; ++frame) {
    layer.set_position(frame % 12, 0);
    run();
}
echo("Rendered 24 live frames");
quit();
```

For a headless scene check, run `SDL_VIDEODRIVER=dummy freej -c -D 1 -s 80x60 -j show.js` and check its completion message. Scripted startup quit returns status 1. This draws a live scene. For an exact media file, generate a project or keyframes and use edit render.

For a seeded mark sequence drawn with `GeometryLayer.line()`, try the
[drawing guide's print study](drawing.md).

For a live sound-reactive show, open a real PipeWire source using AudioJack(port, window, rate). Choose the node:port reported by pw-link -o. Attach a TriggerController, implement its frame callback, call audio.fft() there and take one array snapshot with audio.get_harmonics(). The 16 values are in index order 0 through 15. On older builds read audio.get_harmonic(index) for each index after the same FFT call. Map the measured range to the actual live filter parameter and call set_parameter on the attached filter. Register the controller. Inspect examples/javascript/freej_equalizer.js for the callback structure and modern-show.js for an executable scene. The historic port, image and vertigo filter in the equalizer example are site-specific. Offline band magnitudes and smoothing come from the file analyzer; calibrate live harmonic levels independently.

For shared typography and palette roles, see [Design an edit with Impeccable](design.md).
