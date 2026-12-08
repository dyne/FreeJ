---
name: freej-edit
description: Edit and watch saved FreeJ sequences, review layouts and captions, audition cuts, automate effects, script live shows and drawings, and verify deliveries.
---

# Edit with FreeJ

- Watch a saved sequence in its local review window with `freej edit play PROJECT`. Follow the [keynote walkthrough](guide/editor.md#assemble-and-revise-the-keynote) with its [editable project and layout files](guide/editor-demo/keynote).
- Make a file for an interval or a bundle around a join with `freej edit preview`. For a delivery file, use `freej edit render` and `freej edit verify`.
- Use the [JavaScript host](references/scripting.md#drive-a-live-show-with-javascript) for a live performance with layers, controllers or capture inputs.

The [drawing guide](references/drawing.md) covers mark-making and live cues.
It also explains native cue export, pinned readback and replay over sequence footage.
Run the [seeded hatch study](references/drawing.md#run-the-installed-hatch-study)
or [play the two-ink fingerprint](references/drawing.md#play-the-installed-fingerprint-show).

## Start from the media

Create a rough cut natively after probing the inputs. Copy the shipped
`interview.mov` into the edit directory and run this first-edit recipe there:

```sh
freej edit create rough.json --video interview.mov --video-stream 0 --audio interview.mov --audio-stream 1 --duration 3 --fps 25 --size 640 360 --json
freej edit append rough.json --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1 --dry-run --json
freej edit append rough.json --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1 --json
freej edit append rough.json --track audio --input interview.mov --stream 1 --start 3 --duration 1 --id audio-2 --expected-revision 2 --json
freej edit preview rough.json --screen
```

Append defaults to the named track's end; `--at NUM/DEN` chooses an exact
sequence position. Save each applied response's `inverse` object for undo with
`freej edit patch rough.json --patch undo.json --json`. Apply undo against its
returned revision. After a stale retry, validate and reconsider the saved edit.
See [append and undo](guide/editor.md#append-a-clip-with-undo) for stable IDs,
asset reuse and individual source clocks. Use a new destination for create:
it validates before publication and never overwrites.
See [native sequence creation](guide/editor.md#create-a-sequence-from-local-media)
for picture-only, audio-only, separate sound, rational ranges and exact VFR frame
handles. Sources in one file retain their shared clock offsets; separate files
align their decoded origins. Ambiguous streams require explicit absolute indices.

1. Locate the user's FreeJ executable. In a static release it is `bin/freej` relative to the extracted root. Run `freej edit --help` to check the commands and flags shipped by that binary. If a command or option is absent, use a build with the feature. Run `freej edit capabilities --json` for available presets, effect IDs and parameter domains.
2. Run `freej edit probe FILE --json` on each input. Select streams by absolute container index. Inspect rotation, sample aspect, channel count, codec availability and start time. For variable-frame-rate footage request actual presentation intervals with `--video-stream I --frames START:END`.
3. Use a version-2 sequence for multiple clips, audio, text or controls. To extract one range from a single asset, the version-1 project also supports an embedded audio stream. Run `freej edit schema --json` to list contracts and `freej edit schema sequence --json` to read one under the response's `schema` key. Older installations provide schemas in the SDK's `share/doc/freej/editor` directory.
4. Edit the keynote template as JSON or use the optional Python starter below. Set `SKILL` to the directory containing this file and put the chosen executable on PATH. The Python helpers accept an absolute executable path via `FREEJ_BIN`. Supply the intended excerpt length, canvas and cadence. With picture and sound from the same file, pass that path twice. For separate dialogue and music, start with one and add the other as an independent asset, track and clip.

```sh
python3 "$SKILL/scripts/start_sequence.py" rough.json \
  --video interview.mov --video-stream 0 --audio music.wav \
  --duration 3 --fps 25 --size 640 360
freej edit validate rough.json --json
freej edit explain rough.json --frame 12 --json
```

The starter takes the requested duration from the start of each selected stream and places both at project time zero. Supply just one input for picture-only or audio-only sequences. With audio alone, FreeJ renders a black canvas that can carry titles and effects. Use a new project filename beside the desired output assets. Source paths are stored relative to that project. A duration beyond the source handles fails validation.

## Make the edit

- For an Impeccable brief, named type roles, safe-area anchors, Clay text and image layouts, overlays, portrait adaptation or a visual critique, use the [design workflow and two-format interview](references/design.md).

- For rough cuts, J/L cuts, transforms, dissolves, dialogue replacement or ducking, use the [timeline and cut guide](references/timeline.md).
- For captions, fonts, keyframes, filters or music-driven animation, use the [titles, effects and FFT recipe](references/automation.md). It builds on the starter above.
- For generated edits, batch processing, interactive layers, controllers or live FFT, use the [scripting guide](references/scripting.md).

Keep rational times as integer numerator/denominator pairs. A frame number refers to the project cadence in `explain` and to source presentation order in a video clip's source frame range. Look at the frames just before, at and after a cut. Listen to both sides when sound is part of the edit.

## Review a saved sequence

`freej edit preview PROJECT --screen` opens the same player as `play`, including
`--layout`, `--start` and `--pause-at`. Rehearse a trusted local live script with
`freej edit preview --show show.js --screen`. Native encoder activation,
recording and streaming are disabled in this explicit rehearsal mode. Scripts
retain arbitrary program access; rehearsal is not a sandbox. Use `preview
PROJECT -o FILE` for an encoded file.

After saving, press R or choose **Reload** in a named layout. The player validates
the new picture and mix together, retains the playhead and transport state, and
identifies the loaded revision. A shortened edit clamps to its last frame. A
missing selected layout or invalid input leaves the loaded edit usable; select
a surviving layout before retrying. Notes and approvals refer to the loaded
revision and inputs. Replace media files atomically to retain older opened media
for review; in-place writes can invalidate input verification.

Open the version-2 project with FreeJ and its local source assets. Launch
`play` directly. The `scripts/freej_edit.py` helper expects a JSON response.
Use `--start` to open at a chosen Sequence time and `--pause-at` to stop at
a specific time on the first pass.

```sh
freej edit play rough.json --start 00:00:00 --pause-at 00:00:02
```

For a shared edit with named layouts, open the desired view with
`freej edit play PROJECT --layout Portrait`. Press L or focus **Switch
layout** with Tab and activate it with Enter. Compare the layout name,
Sequence and Source in the footer. The switch preserves the paused frame
and keeps the master mix playing during review.

The footer shows the project context and both clocks. Sequence measures
elapsed time in the edit. Source gives the active video's original media
time and shows `--` on a title without video. Press Space to pause or resume, Left to go back five seconds,
Right to advance one frame while paused, or Q to close. Reopen the project
after saving a revision to review the new edit.

To capture feedback, pause on the frame and choose **Add note** or press N.
Type the comment and choose **Save note** or press Enter. The confirmation
identifies the note and the loaded revision. List notes with
`freej edit notes PROJECT --json`, or read one with
`freej edit note PROJECT --id note-1 --json`. Copy `PROJECT.notes.json`
with the project and its assets when handing off the review.

Open the note with `freej edit play PROJECT --note note-1`. The paused window
shows its original revision and position beside the current review context.
If the original layout or occurrence is unavailable, inspect the returned
choices and supply `--layout NAME` or `--frame N` as appropriate.

To sign off on the named layout you watched, pause, choose **Approve layout**
or press A, then confirm the layout and loaded revision. Query the saved
project with `freej edit review-status PROJECT --json`. A layout is approved
only for matching watched inputs. Earlier approvals remain in the shared
`PROJECT.notes.json` review history when the edit or its assets change. Reopen
the project if the player reports that it cannot verify an input.
See the [keynote handoff example](guide/editor.md#hand-off-a-reviewed-revision)
for the note, revised edit and approval history together.

For long sequences use `--timings` to inspect source validation, first
display, five-second backward seeks and peak mixer PCM. The player reads
the needed audio range.

## Deliver

Run `validate` against the requested preset, preview the selected interval or join, then render the complete saved revision and verify that file against the same project.

```sh
freej edit validate rough.json --preset reference --json
freej edit preview rough.json --around-end video-1 -o exit-review --json
freej edit render rough.json --preset reference -o delivery.mkv --json
freej edit verify rough.json delivery.mkv --target technical --json
```

For a named layout, use the same saved revision and ID for both operations:

```sh
freej edit render project.json --layout Portrait -o portrait.mkv --json
freej edit verify project.json portrait.mkv --layout Portrait --target technical --json
```

Verify reports the effective `view` and `identity_version`. New exports bind
version 2 identity to the selected layout and its inputs. Earlier tagged
exports retain version 1 checks against the saved default; untagged files still
fail verification. Keep the saved project and its local inputs with the file.

For a project with named layouts, use the same `--layout NAME` on `explain`,
`swatch`, file `preview` and `render` that you watched in the player. For example,
`freej edit render project.json --layout Portrait -o portrait.mkv --json`.
The response's `view` identifies its ID and dimensions. Omitted `--layout` keeps
the saved `default_layout`; an unknown ID fails before output publication.
Selection retains the saved revision, artwork, placements, captions and shared
master mix. Review status belongs to the revision and inputs that were watched.

Use a fresh destination for a preview bundle. Give the user the playable output, project, and the result of verification. The reference preset carries FFV1 picture and float PCM in Matroska. When capabilities advertise `webm-sdr`, validate its geometry, cadence and audio requirements and render to a .webm file. For web loudness and peak checks select the web target.

Reference verification supports rasters up to 4096 pixels per side and no longer
stops at 300 seconds, 18,000 frames or 2 GiB. File offsets, clocks and counts use
checked 64-bit arithmetic. PCM decode blocks and composed audio windows are
limited to 64 MiB; a very low picture cadence can require a smaller window, so
increase the cadence if `/audio` reports that limit. Source indexes and active
layers still affect memory. Keep writable temporary storage for the exact
loudness and alignment records; `/verification/storage` identifies a scratch
failure. The WebM encoder retains its separate 300-second, 1920-pixel limits.
See [measured long-form coverage](guide/editor.md#verify-the-delivered-file) for
tested deliveries, peak RSS, storage requirements and the opt-in large-file
regression. Report skipped checks separately from successful verification.

Measured GNU/glibc compatibility and strict-static coverage includes a titled
301-second 96×64 reference, 18,240 pictures at 240 fps, a three-picture
3840×2160 render and a valid 2,156,719,111-byte reference with eight-channel
192 kHz PCM. Both profiles found late picture and PCM corruption. Fixed-canvas
keynote checks from 2 to 301 seconds stayed below 30 MiB peak RSS; the 4K case
stayed below 356 MiB. The large-file regression requires
`FREEJ_VERIFY_LARGE_FILE=1` and at least 4 GiB free scratch storage; otherwise it
records a skip. The manual retains the per-profile measurements and test budgets.

## JSON results and patch recovery

Watch a candidate with `freej edit preview PROJECT --screen --proposal PATCH`.
The proposal indicator stays visible; picture and mix use the same validated
candidate, and notes/approvals are unavailable. Closing discards it without
saving project or review data. To keep it, apply the patch with `edit patch`,
then press R in the window to load the saved revision and restore review controls.
Reload without applying returns to the saved edit; a stale patch must be rebuilt.

For coordinated design and sound revisions, use patch v1 `add_title`,
`update_title`, `remove_title`, and the corresponding `_effect` and `_reaction`
operations with `id` and complete `value` objects (remove omits `value`). Named
layout `_title_placement` and `_clip_placement` operations also require `layout`;
the value retains the title/clip ID. `set_track_mix` uses `track` and a complete
mix `value`, or null to restore defaults. Inspect `edit schema patch --json`.
Add targets before references and remove references before targets. Dry-run the
coordinated patch, apply once, and save the returned inverse unchanged for undo.
Adds may use `before` with a sibling ID; inverse order and generated `drop_empty`
fields restore the previous object order and absent optional collections.

`create`, `append`, `probe`, `validate`, `explain`, `audio-tap`, `analyze`, `index-boundaries`,
`suggest-cuts`, `schema`, `layout`, `import-srt`, `suggest-captions`,
`capabilities`, `swatch`, `verify`, `notes`, `note`, `review-status` and
`patch` require `--json`. `preview` and `render` accept it as an option.
Use `play` for the interactive window without `--json`.
The `preview --screen` forms also run interactively without `--json` or output
options; `--show` accepts only the trusted local script and `--screen`.

Commands run with `--json` return one object on stdout and diagnostics on
stderr. Inspect `error.code`, `error.field` and `error.message` on failure.
If `patch` returns `stale_revision`, the saved project and source files
retain their bytes. Run `validate PROJECT --json` again, reread the cut or
cue and rebuild the patch against the current revision. Dry-run it before
applying. Check `capabilities` when a preset or effect is unavailable.
