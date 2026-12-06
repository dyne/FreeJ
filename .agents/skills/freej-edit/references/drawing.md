# Direct a drawing in FreeJ

Start with one visible action. In this study a dark crease leads the eye
through a folded strip of paper. Short, parallel marks build its shadow.
A rust-colored impression slips below the crease for one beat, then the
print rests.

| Direction | Decision | FreeJ action |
|---|---|---|
| shape | Lead with the crease. Let hatching give the fold some weight. | Draw the three segments in `crease` first, then add `hatches` from top to bottom. Check that the crease reads before the shadow fills. |
| extract | Name the inputs that make the print repeatable. | Record `seed` and the `paper`, `ink` and `accent` roles in `palette`. Compare the same integer frame twice with those inputs fixed. |
| colorize | Give the crease and shadow one dark ink. Reserve the warm ink for the second impression. | Set `palette.ink` for the crease and rows and `palette.accent` for the second crease. Look for each color along the edge where the impressions separate. |
| animate | Put one accent after the shadow has filled. Hold the view during the draw-on. | Displace the accent layer by `accentOffset` on frames 24–27. A live control can supply that value at the start of the cue. Check when the warm edge appears and where it settles. |
| quieter / bolder | Decide whether the shadow needs more air or the beat needs more separation. | Widen `spacing` for a quieter shadow. Increase `accentOffset` for a bolder beat. Compare the same cue in the two takes. |
| layout / adapt | Keep the fold intact in landscape and portrait. | Scale from the shorter canvas side and place the center at `centerY`. Run at 320×180 and 180×320. Check the strip's edges and the paper around it. |
| critique / polish | Check that the reveal, accent and rest each read at show speed. | Watch the frames in the cue sheet. Set `reducedMotion` to see the composed still and compare it with the resting frame. |

Closer hatch rows leave less paper showing, so the shadow reads darker.
Wider gaps let the paper through and lighten the same area. Generate the
endpoint variations once from a seed, then keep the marks in drawing
order. A later frame adds a longer prefix of the same list. To draw one
frame on its own, clear the two ink layers and replay that prefix with the
accent for that frame. Keep the seed, palette and performer value with
the frame when comparing two takes.

Treat the two ink layers as printing plates on the same sheet.
The key impression carries the crease and hatches. The accent impression
reuses the crease coordinates and leaves the rest of the sheet clear.
Once the key is legible, shift the accent a few pixels so a warm edge
peeks out beneath it. Use transparent `GeometryLayer` surfaces and
`line()` for both impressions.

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
check, set `SDL_VIDEODRIVER=dummy` when launching.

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
check, set `SDL_VIDEODRIVER=dummy` when launching.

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
const paper = new GeometryLayer(width, height);
const accent = new GeometryLayer(width, height);
const ink = new GeometryLayer(width, height);
for (const layer of [paper, accent, ink]) {
    if (!add_layer(layer)) throw new Error("Could not attach drawing layer");
    layer.start();
}
paper.color(...palette.paper);
paper.clear();
for (const layer of [accent, ink]) {
    layer.set_blit("SRCALPHA");
    layer.color(0, 0, 0, 0);
    layer.clear();
}

const crease = [[-54, 9, -12, 1], [-12, 1, 24, -8], [24, -8, 54, -10]];
const hatches = [];
let state = seed >>> 0;
for (let row = -34; row <= 34; ++row) {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    if ((row + 34) % spacing !== 0) continue;
    const inset = Math.round(Math.abs(row) * 0.8);
    hatches.push([-52 + inset, row + 9, 52 - inset, row - 9 + (state >>> 30)]);
}

function stroke(layer, [x1, y1, x2, y2]) {
    layer.line(x(x1), y(y1), x(x2), y(y2));
}

set_clear_all();
set_fps(24);
ink.color(...palette.ink);
accent.color(...palette.accent);
for (const mark of crease) stroke(accent, mark);
accent.set_position(width, 0);
let drawn = 0;
for (let frame = 0; frame < 48; ++frame) {
    if (frame === (reducedMotion ? 0 : 1)) {
        for (const mark of crease) stroke(ink, mark);
    }
    const count = reducedMotion ? hatches.length
        : Math.floor(hatches.length * Math.min(frame, 20) / 20);
    while (drawn < count) stroke(ink, hatches[drawn++]);
    if (reducedMotion || frame >= 24) {
        const offset = reducedMotion || frame >= 28 ? 1 : accentOffset;
        accent.set_position(0, Math.round(offset * scale));
    }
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
