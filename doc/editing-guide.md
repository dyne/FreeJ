# FreeJ edit tutorial

Preview a cut between two color cards, reverse the wipe, and export your version. The first exercise uses FreeJ and the files that ship with it. Once you've rendered the cut, you can try the same effect live or use JavaScript to build another saved edit.

## Choose a saved edit or a live show

| File | What FreeJ does with it |
|---|---|
| `join.json` | A saved timeline. It tells `freej edit` which media to open, where to cut, and which effects to apply. |
| `A.mov` and `B.mov` | The two source movies. The timeline looks for them relative to its own file. |
| `fader.js` plus the PNG cards | A live show. `freej -j` runs the script and lets it choose what appears on each frame. These scripts look for their media and helpers from the working directory. |

Start with `join.json`. You'll use the JavaScript files later.

## Find the example files

| Where you are | Where the cards and scripts live | Which executable to use |
|---|---|---|
| Git checkout | `doc/editor-demo/transitions` | An absolute path to a built or installed FreeJ with the bundled effects |
| Extracted static release | `examples/transitions`, relative to the extracted `freej/` directory | `bin/freej` in that same `freej/` directory |
| One-line install | `~/.local/share/freej/current/examples/transitions` | `~/.local/share/freej/current/bin/freej` |
| Native CMake install | `share/doc/freej/editor/transitions` under the install prefix | The matching installed `bin/freej` under that prefix |

`examples/transitions` is the release archive's layout. In Git, open `doc/editor-demo/transitions/fader.js` beside `join.json` and the cards. In both layouts the live scripts include helpers from the sibling `lib/` directory. Git's `doc/editor-demo/lib` points to `scripts/javascript/lib`, where the helpers are maintained.

The commands create files and directories beside the source media. Use a fresh extraction, or copy the example and its sibling `lib/` directory to a writable location. When copying from Git, follow the `lib/` symlink so your copy contains the helpers.

Set `FREEJ` to the full executable path so it still works after you change directories. For an extracted release, start inside its `freej/` directory.

```sh
export FREEJ="$PWD/bin/freej"
cd examples/transitions
```

For the one-line install with its default paths, run these from any directory.

```sh
export FREEJ="$HOME/.local/share/freej/current/bin/freej"
cd "$HOME/.local/share/freej/current/examples/transitions"
```

For Git, start at the checkout root and substitute the absolute path to your built or installed executable.

```sh
export FREEJ=/absolute/path/to/freej
cd doc/editor-demo/transitions
```

## Read the saved wipe

### Watch the cut

Run these commands beside `join.json`. The first checks that FreeJ can open and resolve the timeline. The second makes a short video around the start of the second shot.

```sh
"$FREEJ" edit validate join.json
"$FREEJ" edit preview join.json --around shot-b --context-frames 5 -o join-review --json
"$FREEJ" edit swatch join.json --frame 15 -o midpoint --json
```

Open `join-review/preview.mkv` in a video player. The cards are only 32 by 16 pixels, so zoom in. In `midpoint/after.bmp`, the red card fills the left half and the blue card comes in from the right.

### Find the cut in JSON

Open `join.json` and find `shot-b` in `clips`. The `assets` list names the movie files. A clip uses one of those assets and tells FreeJ which frames to take and when to play them.

```json
{
  "id": "shot-b",
  "asset": "B",
  "at": {"num": 15, "den": 25},
  "range": {"unit": "frames", "start": 5, "end": 20}
}
```

This excerpt leaves out the clip's track, stream and transform settings. `range` takes frames 5 through 19 from B. `at` puts that material at 15/25 seconds on the timeline. At 25 frames per second, that's frame 15. The `transitions` entry uses five frames around that cut, starting at frame 13 and ending at frame 17.

### Reverse the wipe and export it

Make a copy of `join.json` and change the transition's `plugin` from `builtin:sleid0r_wipe-left` to `builtin:sleid0r_wipe-right`. This command makes that same change without opening a text editor.

```sh
sed 's/"builtin:sleid0r_wipe-left"/"builtin:sleid0r_wipe-right"/' join.json > my-wipe.json
"$FREEJ" edit validate my-wipe.json
"$FREEJ" edit swatch my-wipe.json --frame 15 -o my-midpoint --json
```

Open `my-midpoint/after.bmp` beside `midpoint/after.bmp`. Blue now enters from the left. The two shots still meet at the same time.

```sh
"$FREEJ" edit render my-wipe.json --preset reference -o my-wipe.mkv --json
"$FREEJ" edit verify my-wipe.json my-wipe.mkv --target technical --json > verified.json
```

Play `my-wipe.mkv`. It has 30 frames and no sound. In `verified.json`, look for `"ok": true` and `"decoded_frames": 30`. On a desktop you can also open the saved sequence with `"$FREEJ" edit play my-wipe.json --pause-at 00:00:00`. Right steps a frame, Space plays, Q closes the window, and R reloads a saved change at the playhead.

### Check a project while you edit

Use `edit validate` after changing a project. It checks JSON syntax, the project fields, media and stream references, timing, and installed effects. `unknown-plugin.json` is an example of a project that has the right shape and still fails FreeJ's project check.

```sh
"$FREEJ" edit validate unknown-plugin.json
```

FreeJ names the transition and points to `/transitions/0/plugin`, the plugin on the first transition. It suggests checking which effects your build provides. Add `--json` if a script needs the detailed report or the structured error.

For field names and types, use the JSON Schema in `doc/editor-sequence.schema.json` in Git. Its `$ref` entries also use the other schema files in `doc/`. Configure your editor or validator to resolve those files from the same checkout. The CLI can show the sequence schema in its `schema` result field.

```sh
"$FREEJ" edit schema sequence --json
```

## Write the same timeline in YAML

Open `join.yaml` beside `join.json`. It describes the same timeline and leaves room for comments about the edit. The importer takes one YAML document with text keys and ordinary values. Use `true`, `false` and `null` for those values, and quote strings that look like numbers or booleans. Write out any values you would otherwise share with YAML anchors or aliases.

The importer needs Python 3 and PyYAML. On Debian or Ubuntu, the package is `python3-yaml`. You can also install PyYAML in a Python virtual environment. From the extracted release's `examples/transitions` directory, run the following command.

```sh
python3 ../../.agents/skills/freej-edit/scripts/import_yaml.py join.yaml -o from-yaml.json --freej "$FREEJ"
"$FREEJ" edit play from-yaml.json
```

In the Git checkout, use `../../../.agents/skills/freej-edit/scripts/import_yaml.py` from `doc/editor-demo/transitions`. A native CMake installation puts the importer under `share/doc/freej/skills/freej-edit/scripts/`.

The importer checks your project with FreeJ before saving. Choose a new JSON filename beside the YAML file so both use the same media paths. Keep editing the YAML and import it to a new filename whenever you want to audition another version. FreeJ's editor reads and works on the imported JSON.

## Compare filter placement

Try this if you want to understand why the same filter can give you two different pictures. Both examples use the original wipe. `filter-a.json` inverts A before the mixer sees it. `filter-output.json` inverts the composed track, so the change affects B too.

```sh
"$FREEJ" edit swatch filter-a.json --frame 15 -o treated-a --json
"$FREEJ" edit swatch filter-output.json --frame 15 -o treated-output --json
```

Open `treated-a/after.bmp` and `treated-output/after.bmp`. In the first picture, the blue part stays blue. In the second, it turns yellow.

### Inspect the exact frames

`edit explain` shows what FreeJ resolves at a particular frame. The report below gives the midpoint progress as `mixers[0].progress_value = 0.5`. It also lists `scoped_effects`, which tells you where filters run and which clock drives their controls.

```sh
"$FREEJ" edit explain join.json --frame 15 --json > midpoint.json
"$FREEJ" edit swatch join.json --frame 12 -o before-join --json
"$FREEJ" edit swatch join.json --frame 13 -o first-overlap --json
"$FREEJ" edit swatch join.json --frame 17 -o last-overlap --json
"$FREEJ" edit swatch join.json --frame 18 -o after-join --json
```

For comparison, export and verify both filtered versions.

```sh
"$FREEJ" edit render filter-a.json -o filter-a.mkv --json
"$FREEJ" edit verify filter-a.json filter-a.mkv --target technical --json
"$FREEJ" edit render filter-output.json -o filter-output.mkv --json
"$FREEJ" edit verify filter-output.json filter-output.mkv --target technical --json
```

If you want to compare pixels, here are the values in each folder's `after.bmp`. The coordinates are zero-based and the colors are RGB.

| Project / frame | Pixel (0,8) | Pixel (31,8) |
|---|---|---|
| `join.json` / 12, 13 | (192,32,16) | (192,32,16) |
| `join.json` / 15 | (192,32,16) | (16,64,224) |
| `join.json` / 17, 18 | (16,64,224) | (16,64,224) |
| `filter-a.json` / 15 | (63,223,239) | (16,64,224) |
| `filter-output.json` / 15 | (63,223,239) | (239,191,31) |

At the untreated midpoint, the wipe blends column 16 to `(104,48,120)`. Clip chains run before transforms and mixers. Track chains run after the track has been composed. A master chain can run before or after titles.

## Play the live examples

Stay beside the PNG cards. Run these on a desktop to see the picture. Each show runs for 25 frames, so it is over quickly. For a headless check, set `SDL_VIDEODRIVER=dummy`.

```sh
"$FREEJ" -c -s 32x16 -j fader.js
"$FREEJ" -c -s 32x16 -j dip.js
"$FREEJ" -c -s 32x16 -j backdrop.js
"$FREEJ" -c -s 32x16 -j print.js
```

| Script | What to look for |
|---|---|
| `fader.js` | A to B through the same wipe style as the saved edit. It sweeps progress from 0 to 1 in a frame callback. |
| `dip.js` | At progress `.5`, the two images give way to a solid blue card `(51,102,153)`. |
| `backdrop.js` | A soft, dimmed background with a sharp foreground rectangle. |
| `print.js` | A two-color luminance map. Try a full-canvas grayscale image to see the change across tones. |

Open `fader.js` and follow `source`, `Picture.transition`, then `trigger.frame`. The script opens and attaches both images, waits for them to have frames, and renders the mixer on the current screen. Change the progress callback to hold the wipe at `.5`. To invert only A, pass a `Picture.filter(A, "builtin:invert0r", {})` node as the first input. To invert the finished image, wrap `join` in the same filter and render that node.

The examples print `FADER_COMPLETE` or `RECIPE_EXAMPLE_COMPLETE` before calling `quit()`. FreeJ returns exit status `1` for this startup-script exit. Check the completion message as well as the status. The headless editing commands above return `0` on success.

## Use JavaScript to write a saved edit

`save-dip.js` reads `join.json` as a template. It takes five frames from each movie, aligns the two source occurrences, and uses `PictureRecipes.lower` to expand a timed dip into a new saved sequence. The script prints the sequence as JSON. The CLI then validates and renders that file on its own timeline.

Open the generated JSON to see what the script authored. A `transitions` record joins adjacent clips using their handles. A `composites` record lists the mixer, its ordered inputs, and the interval to render. The dip has two composite intervals and an opaque solid generated from filters. The saved renderer reads those instructions directly.

```sh
status=0
SDL_VIDEODRIVER=dummy "$FREEJ" -c -s 32x16 -j save-dip.js > saved-dip.log || status=$?
test "$status" -eq 1
sed -n 's/^FREEJ_PROJECT //p' saved-dip.log > saved-dip.json
"$FREEJ" edit validate saved-dip.json --json
"$FREEJ" edit swatch saved-dip.json --frame 2 -o dip-midpoint --json
"$FREEJ" edit render saved-dip.json -o saved-dip.mkv --json
"$FREEJ" edit verify saved-dip.json saved-dip.mkv --target technical --json
```

Open `dip-midpoint/after.bmp`. Its solid midpoint matches the blue in `dip.js`. Both call the same recipe helpers. The live example shows a sampled frame, while the saved example has five frames at a fixed cadence and can be rendered again from the JSON and its movie inputs.

## Try a larger project

You can have FreeJ write a starter sequence for your own footage with `edit create`. Try it on card A first. The command writes a new file beside the media and checks the requested source range.

```sh
"$FREEJ" edit create first-edit.json --video A.mov --frames 5:20 --fps 25 --size 32 16 --json
```

Open `first-edit.json` and compare it with `join.json`. It has one asset and one clip. Use `edit append` to add material to an existing track, or try one of the larger examples below.

| Example | In Git | In the static archive |
|---|---|---|
| River at dawn, with dialogue, music, and two saved revisions | `doc/editor-demo/interview.py` and its two assets | `examples/interview/` |
| Landscape and portrait redesign of that interview | `doc/editor-demo/design_study.py` | `examples/interview/design_study.py` |
| Live layout gallery, inset, and animated title | `doc/editor-demo/layouts/` | `examples/layouts/` |
| Keynote sequence, a portrait placement, and example patches | `doc/editor-demo/keynote/` | `.agents/skills/freej-edit/guide/editor-demo/keynote/` |

For River at dawn, return to the extracted `freej/` root and run `python3 examples/interview/interview.py --output review --cache review-cache` with Python 3.11 or newer. Open `review/contact-sheet.html` and compare the exit and return around the cut. The recipe saves `review/revision-1.json` and `review/revision-2.json` beside their media. With the same `FREEJ` variable, run `"$FREEJ" edit explain review/revision-1.json --frame 64 --json` and `"$FREEJ" edit preview review/revision-1.json --around return -o return-window --json` to trace the decisions. The first exit is at frame 64, and the second is at 66. Listen for dialogue and music continuing across the picture cut.

Use `freej edit --help` for the commands in your build. In Git, see `doc/editor.md` for the full editor reference, `doc/scripting-picture.md` for the Picture API, and `doc/scripting-recipes.md` for the recipe controls. The archive has all three in `.agents/skills/freej-edit/guide/`.
