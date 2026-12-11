# Local exact editing

For a first edit, start with the two-shot walkthrough in [the editing guide](editing-guide.md). It explains saved JSON and live JavaScript and takes you from the source cards to a verified delivery.

The analysis and export commands run headlessly before live context startup.
They need no display, audio server, network service, project scripts or system
`ffmpeg` executable. They use the profile's pinned FFmpeg libraries. The existing
live invocations keep their defaults.

```
freej edit probe interview.mov --json
freej edit probe interview.mov --json --video-stream 0 --frames 100:150
freej edit validate project.json --json
freej edit explain project.json --frame 0 --json
freej edit render project.json -o reference.mkv
freej edit validate project.json --preset webm-sdr --json
freej edit render project.json --preset webm-sdr -o delivery.webm --json
freej edit verify project.json delivery.webm --json
freej edit preview project.json -o preview.mkv --scheduler timeline
```

Preview and render use the `timeline` scheduler by default. An explicit
`--scheduler timeline` selects the same policy. The default `reference` preset
creates a lossless A/V artifact for the project's declared interval. Trim that
interval to make a short preview. Results identify the command and scheduler.
An explicit `live` scheduler is rejected before the project or output is opened.

For named layouts, use the same saved view for inspection and file output:

```sh
freej edit explain project.json --layout Portrait --frame 75 --json
freej edit swatch project.json --layout Portrait --frame 75 -o portrait-swatch --json
freej edit preview project.json --layout Portrait -o portrait-preview.mkv --json
freej edit render project.json --layout Portrait -o portrait.mkv --json
```

These commands return `view` with the resolved `id`, `width` and `height`.
Selection uses the player's layout resolver and includes that view's artwork,
clip placement, titles and captions. The shared cadence and master mix stay on
the saved sequence clock. Omit `--layout` to retain `default_layout`; an unknown
ID fails before creating a file or bundle. A version-1 or unnamed sequence has
a null view ID and accepts no named selection. Cut bundles also accept
`--layout` with `--around` or `--around-end`, including a proposed patch.
The saved project and review notes are unchanged by selection.

Verify a named delivery against that same saved revision and layout:

```sh
freej edit render project.json --layout Portrait -o portrait.mkv --json
freej edit verify project.json portrait.mkv --layout Portrait --target technical --json
```

New exports carry identity version 2 and the resolved view ID and dimensions.
Verification reports `identity_version` and `view`, and rejects a different
layout even when both layouts have the same dimensions. The identity also binds
the project, media, fonts, effects, geometry cues, selected artwork and captions.
Omitting `--layout` still selects the saved default. Earlier tagged exports
without an identity version retain their original identity checks and verify
only against that saved default; they report version 1. Untagged files and
changed revisions or inputs retain their verification failures. Selection and
verification leave the project and its review notes unchanged.
Scene identities use the input snapshots consumed during rasterization. A
changed selected scene, image or scene font prevents publication and preserves
the previous output; inputs belonging only to another layout do not affect it.

## Create a sequence from local media

`edit create` writes a new version-2 sequence from selected picture and/or sound.
Probe each input first; stream indices are absolute container indices. An
unambiguous decodable stream is selected automatically. Multiple decodable
streams of the requested kind require an explicit `--video-stream` or
`--audio-stream`. Passing only `--video` creates a silent picture sequence;
passing only `--audio` creates sound over a black canvas.

```sh
freej edit create rough.json --video interview.mov --video-stream 0 \
  --audio interview.mov --audio-stream 1 --duration 3 --fps 25 --size 640 360 --json
freej edit play rough.json
freej edit create picture.json --video interview.mov --frames 25:75 --fps 25 --json
freej edit create music.json --audio river-bed.wav --start 1/2 --duration 3/2 --json
```

The destination's parent directory must exist. Assets are stored relative to
that directory, so the project and media can move together. Validation completes
before atomic publication, and retries, concurrent creates and existing symlinks
never replace a destination. The JSON result includes the saved `project`,
resolved source handles, selected absolute streams and output counts.

`--duration` and optional `--start` are exact nonnegative rational seconds,
written as integers or `NUM/DEN`; duration must be positive. Start is an offset
from the decoded source origin, including sources with nonzero timestamps or
missing container start metadata. For picture and sound from the same file,
the common origin is the earliest selected decoded start. Their source clocks
remain synchronized: a later stream begins later on the sequence, with black
or silence in the uncovered interval. The requested interval must fit their
combined decoded handles and intersect both selected streams. For distinct
files, each source starts from its own decoded origin plus the requested
offset, and each must contain the complete duration.

Alternatively `--frames START:END` selects a nonempty half-open range in the
selected video's decoded presentation order. It excludes `--start` and
`--duration` and uses the exact displayed frame boundaries even for VFR input.
Sound from that same file follows the selected source clock; separate sound
starts from its own decoded origin for the selected duration. No source time
is rounded to output cadence. `--fps NUM/DEN` defaults to 25 and accepts up to
240 fps; `--size WIDTH HEIGHT` defaults to 640 by 360, with each side in
1..4096. Output sound is 48 kHz stereo. Source handle and format restrictions
are the same as `edit validate`.

## Append a clip with undo

Append selects one stream for an existing named track. The track's kind selects
picture or sound, and `--stream` is an absolute container index. A unique
decodable stream of that kind can be selected automatically. Use the same
`--duration`/`--start` range syntax as create, or `--frames START:END` for video.
The saved canvas, cadence, other clips and mix settings stay in effect.

```sh
freej edit append rough.json --track video --input interview.mov --stream 0 \
  --start 3 --duration 1 --id video-2 --expected-revision 1 --dry-run --json
freej edit append rough.json --track video --input interview.mov --stream 0 \
  --start 3 --duration 1 --id video-2 --expected-revision 1 --json
freej edit append rough.json --track audio --input interview.mov --stream 1 \
  --start 3 --duration 1 --id audio-2 --expected-revision 2 --json
freej edit preview rough.json --screen
```

Placement defaults to `--at end`: the maximum clip end on that track, or zero
on an empty track. `--at NUM/DEN` places the clip at an exact nonnegative sequence
time, including a gap or overlap. Placements precede any existing track delay.
Source start remains its decoded origin plus `--start`; exact frame ranges keep
their original displayed timestamps. Each append adds one clip. When adding
picture and sound with different source origins, choose their sequence placements
explicitly to preserve the intended offset.

Matching canonical media paths reuse their existing asset ID. New media gets a
project-relative asset path. `--id` must be globally unique; when omitted, FreeJ
chooses the first available `clip-N`, with `asset-N` for new media. Existing IDs
are preserved. Dry-run and apply against the same revision produce the same IDs,
project and inverse. An exhausted or stale expected revision fails without
changing the project. If another writer changes it between selection and apply,
the shared patch lock rechecks the revision before publication.

The JSON response has the normal patch `dry_run`, `applied`, `previous_revision`,
`revision`, `affected`, `project`, `resolved` and `inverse` fields, plus the
selected `clip`, `track` and executable `patch`. Save the returned `inverse`
object as `undo.json` and apply it with `freej edit patch rough.json --patch
undo.json --json`. Undo restores the prior content and advances the revision;
it also removes an asset introduced by that append. Its generated
`remove_appended` operation requires the exact appended last clip and asset.
Reapplying the original append with its old expected revision returns
`stale_revision`. Dry-run performs validation without writing the project,
lock or analysis cache.

The patch schema exposes `append` with a complete clip and a new asset or null
for asset reuse, and its generated inverse `remove_appended`. Both use the same
validation, revision lock and atomic project publication as other patch operations.

## Review a saved sequence in a window

`freej edit play` opens one version-2 sequence in a local SDL window. It uses
the timeline compositor, including the saved transforms, titles and effects,
and plays the master PCM mix through the default audio device. The device's
consumption of the queued samples drives the picture clock. Silent sequences
use a monotonic clock. Playback reads the source media directly.

`freej edit preview PROJECT --screen` opens this same player with `--layout`,
`--start`, `--pause-at` and the normal review controls. It displays the current
picture and plays the master mix without starting an encoder or creating a
preview file. File preview remains `freej edit preview PROJECT -o FILE`.
Output options, `--json` and file-preview options cannot accompany `--screen`.

To watch a candidate, run `freej edit preview PROJECT --screen --proposal PATCH`
with optional `--layout`, `--start` and `--pause-at`. FreeJ dry-runs the
revision-checked patch and plays its validated picture and master mix together.
The window title and amber footer identify **PROPOSAL - NOT SAVED** throughout
playback, seeking and layout switching. A stale or invalid patch fails before
opening the window. No encoded preview, project revision, analysis cache or
review history is written by the audition. Notes and approvals are unavailable
for a proposal, and `--note` cannot be combined with it.

Close with Q, Escape or the window close button to discard the candidate.
To keep it, apply the same file with `freej edit patch PROJECT --patch PATCH
--json`, then press R or **Reload** in the window. Reload opens the saved edit at
the playhead, clears the proposal indicator and restores saved-revision review
controls. Reload without applying simply returns to the saved edit. A failed
reload keeps the current candidate and its indicator. The patch file is read at
launch; changing it later does not change the loaded candidate.

To rehearse a live show, run `freej edit preview --show SHOW.js --screen`.
Shows are trusted local JavaScript programs, with the same layers and
controllers as `freej -j SHOW.js`. Relative show assets resolve from the
working directory. Rehearsal disables native encoder activation, file
recording and streaming, including calls made by the script, and reports
each denied operation. It does not sandbox arbitrary script filesystem or
network operations. Use the classic live command for recording a performance.
The host retains its startup-script quit status of 1.

### Save a standalone geometry cue

The trusted JavaScript host provides `layer.exportCue(relativePath, JSONtext)`.
It validates a version-1 geometry cue (`freej edit schema geometry-cue --json`), writes
a new file atomically, and returns the SHA-256 of its canonical JSON bytes.
Choose a new path for each revision; an existing file is never overwritten.
Run the host from the project directory. Paths must be canonical relative
paths with no `.`/`..` components or symlink traversal.

Copy the shipped `fingerprint-show.js` and set `exportPath` to
`"fingerprint-v1.json"`. Then run `freej -c -s 320x180 -j fingerprint-show.js`
from that directory. The script prints the saved path and SHA-256 and exits
with the host's startup-script quit status of 1. Its default score records 80
frames at 24 fps. To capture a performance, set `controlSamples` to an ordered
array of `{reveal, displacement}` numeric samples, one per output frame;
reverse reveal and independent positive/negative slip are supported. An
uncaptured keyboard or device value is never consulted during replay.

The cue stores seed, canvas coordinates, ordered path definitions, layer order,
cadence and resolved drawing commands for every frame, plus numeric control
samples for provenance. Colors are packed `0xRRGGBBAA`, with straight alpha.
Each frame/layer starts with `clear`, followed by `stroke` or `circle_fill`.
Stroke progress measures normalized path length, offsets use canvas pixels,
and the native live path flattener and rasterizer evaluate both modes.
The frame at index n covers `[n*den/num, (n+1)*den/num)`; seeking evaluates its
complete drawing independently. The schema documents the bounded byte,
geometry, frame and command budgets. Unsupported commands, nonfinite values,
bad offsets and unknown versions fail before publication.

For standalone readback, create a matching `GeometryLayer` and call
`layer.cueFrame("fingerprint-v1.json", SHA256, frameIndex, layerIndex)`.
It checks the pinned bytes and publishes only the requested layer's drawing.
Attach cue layers to a screen in their declared order and use `SRCALPHA`.
Reading a cue never evaluates project JavaScript. This standalone host API
also supplies the same drawing inputs used by sequence composition.

### Save and replay a Cairo vector cue

Cairo-enabled builds also accept `freej-vector-cue` version 1. Its frame
and layer timing match geometry cues. Each layer stores a self-contained
Cairo command list with a full-canvas clear first and fresh drawing state.
Use path commands to preserve Bézier curves, compound fills, and transforms.
A cue never executes the authoring script during playback. Run
`freej edit schema vector-cue --json` for the format.

`VectorLayer.exportCue(path, JSONtext)` validates every frame before writing
to a new project-relative path. It returns the SHA-256 of the saved bytes.
Use `VectorLayer.cueFrame(path, sha256, frame, layer)` to draw one frame
on a matching canvas. The editor accepts both formats in the
`geometry_cues` binding below and uses the same range, layout fit, and
digest checks. The `freej` skill’s drawing guide includes a runnable
`vector-overlay.js` example that binds a transparent cue over footage. Saved vector
frames can also use trim windows, dashes, nested affine transforms, clips,
opacity groups, alpha masks, mask blur, and gradients.

### Filter part of a live VectorLayer

Use `frame.effectGroup({plugin, controls, opacity, padding, time, tint, mask}, draw)`
inside a synchronous `VectorLayer.draw()` callback. The group starts
transparent, inherits the current ink, stroke style and transform, and
has a fresh path. `draw` receives its own temporary drawing target.
Earlier layers and earlier marks on the frame stay out of the filter input.
After filtering, FreeJ composites the result over the frame with source-over.
The surrounding clip still applies, and the complete frame publishes when
the outer draw succeeds.

- `plugin` is an installed one-input frei0r ID from `freej edit capabilities`.
  `controls` is an optional object of typed `pN` values. `time` is in seconds
  and defaults to zero. Each call creates a fresh plugin instance.
- `opacity` scales the filtered result from 0 to 1 and defaults to 1. The
  adapter passes straight alpha to the filter and associates the result
  before handing it back to Cairo.
- `tint` is optional packed `0xRRGGBBAA`. With a tint, the engine passes
  input coverage as opaque grayscale, then uses the filtered red channel
  as coverage for the tint. Use this with filters such as `builtin:IIRblur`
  that leave alpha unchanged. The blur can spread outside the original stroke.
- `padding` adds transparent pixels on each side before rounding up to the
  filter's multiple-of-eight dimensions. It defaults to 16, accepts integers
  from 0 to 128, and must leave the padded canvas at or below 2048 per side.
- `mask` is an optional synchronous drawing callback. Its alpha constrains
  the filtered output. Leave it out to let the halo spread.

Nested effect groups are rejected. A callback error, a rejected drawing
operation, or a filter failure leaves the previous frame visible. Live
plugin groups are a scripting API. For saved vector cues, use
`beginGroup`, `beginMask`, `blurMask(radius)`, `endMask` and `endGroup`, or
generate those commands with `lib/vector-glow.js`. The glow helper keeps
both halo gains independent of the sharp core's opacity.

### Put a geometry cue over footage

Add an optional `geometry_cues` array to a version-2 sequence. To place the
fingerprint ink over the first 80 cue frames at sequence time zero, use the
SHA-256 printed by export:

```json
"geometry_cues": [{
  "id": "fingerprint-ink", "path": "fingerprint-v1.json",
  "sha256": "REPLACE_WITH_EXPORTED_SHA256",
  "at": {"num": 0, "den": 1}, "range": {"start": 0, "end": 80},
  "layers": [1], "fit": "fit"
}]
```

`layers` selects unique cue layer indices in their saved order. The fingerprint
example saves paper at index 0 and ink at index 1; select only 1 to retain the
footage underneath. Bindings paint in array order above the video tracks and
layout artwork, below titles, subtitles and effects. Each cue canvas is
contained and centered in the selected layout, with transparent letterbox
and nearest pixel-center sampling. Colors are composited as straight alpha
over the existing picture in SDR RGB code values, rounded to the nearest
integer. Primitive marks use the same native raster behavior as live drawing.

At sequence time t, the cue frame is `start + floor((t-at)*cueCadence)`.
The range is half-open and the cue disappears at `at+(end-start)/cueCadence`.
Its interval must fit inside the sequence duration. Sequence cadence may
differ from cue cadence; no live tick, interpolation or prior seek affects
the selected drawing. Up to 16 bindings with 16 MiB of resolved cue data are
supported. `explain --frame N` identifies active cue frames and their pins.

Open the sequence with `play` or `preview --screen`, revise the cue to a new
file or update its pin after reviewing changed bytes, then press R to reload.
Validation loads the complete cue before replacing the current picture and
mix; a missing file, old pin or malformed cue keeps the prior view usable.
Notes and approvals bind the consumed cue bytes. Rendered delivery identity
also includes the cue digest, and `verify` rejects a delivery from another
cue revision. Native replay reads saved data and never runs project JS.

### Assemble and revise the keynote

Start with raw inputs from the synthetic fixture or the same files from
another editor. To make the fixture from a source checkout, run the following
once. Generation uses Python and FFmpeg with `drawtext`. The edit starts with
the raw files listed below. The fixture's generated project files are optional
references.

```sh
python3 tests/editor/keynote_fixture.py "Keynote source" --portrait
```

Set `SKILL` to the directory containing the `freej` skill's `SKILL.md`.
Its `guide/editor-demo/keynote` directory contains the project, scene and
patch templates. In a checkout they are also at `doc/editor-demo/keynote`.
With the raw files in `Keynote source`, set up a new edit directory.

```sh
KEYNOTE_TEMPLATE="$SKILL/guide/editor-demo/keynote"
mkdir -p "Keynote edit/source/portrait-layout"
cp "$KEYNOTE_TEMPLATE/"*.json "Keynote edit/"
cp "Keynote source/keynote.mkv" "Keynote source/slide.mkv" \
  "Keynote source/DejaVuSans.ttf" "Keynote source/glossary.srt" "Keynote edit/source/"
cp "Keynote source/portrait-layout/upper.png" "Keynote source/portrait-layout/lower.png" \
  "Keynote edit/source/portrait-layout/"
cd "Keynote edit"
```

The file layout is:

```text
Keynote edit/
  project.json
  portrait.json
  trim.patch.json
  caption.patch.json
  source/
    keynote.mkv
    slide.mkv
    DejaVuSans.ttf
    glossary.srt
    portrait-layout/
      upper.png
      lower.png
```

Run the following commands from `Keynote edit`. FreeJ reads paths in the
project relative to `project.json` and artwork paths relative to
`portrait.json`. Use a text editor to change the JSON files.

```sh
freej edit --help
freej edit capabilities --json
freej edit schema --json
freej edit schema sequence --json
freej edit schema patch --json
freej edit probe source/keynote.mkv --json
freej edit probe source/slide.mkv --json
freej edit import-srt source/glossary.srt --json
freej edit layout portrait.json --json
freej edit validate project.json --json
```

Check the probe for audio stream 1 in the recording and video stream 0 in
the marked slide. Set `assets[].path` and `clips[].stream` for different
inputs. Each clip's `range` chooses a half-open interval on the Source clock
and its `at` sets its placement on the Sequence clock. Both start at source
5762 seconds and sequence 5 seconds. The `subtitle_attachments` entry binds
the SRT to the marked slide and its stream. For a different SRT, copy
`source_sha256` from the import report and use the new path and digest in the
attachment. Supply a font path and SHA-256 for each title or role using it.

Dry-run and apply the trim patch to save revision 2. It ends both clips at
source 5773.4, so the sequence ends at 16.4 seconds and clips the last cue.
For a different cut, edit the `trim` ranges or add a `move` operation with
the desired absolute `at` time. Then inspect frame 325, at 13 seconds.

```sh
freej edit patch project.json --patch trim.patch.json --dry-run --json
freej edit patch project.json --patch trim.patch.json --json
freej edit explain project.json --frame 325 --json
freej edit play project.json --layout Landscape --start 00:00:03 --pause-at 00:00:13
```

At the pause, use **Switch layout** or L to inspect the same frame in Portrait.
Portrait fits the whole slide into the named `stage` box and uses Lanczos
sampling. The first caption appears over the slide in the starting design.
The layout name is above the Sequence and Source times. Source reads
`01:36:10.000` at sequence `00:00:13.000` and `--` during the title.

Close the player. In `project.json` change the Portrait entry's
`title_placements` value for `opening` from `"y": 135` to `"y": 1530`.
Increment `revision` from 2 to 3 and save. Edit `titles[0].transform` for the
shared title position or `titles[0]` for its text and type styling. Portrait's
per-layout position takes precedence. Change `portrait.json`'s
`caption-region` overlay `y` to 1400 to move the captions below the slide.
Set the caption's type size, measure and safe margins in
`design.roles.caption`. Set dialogue level and limiting on `tracks[].mix`
for `sound`, and the fades on the `Speech` clip. Increment the project
revision when saving further manual changes, including scene changes.

```sh
freej edit validate project.json --json
freej edit explain project.json --frame 75 --json
freej edit play project.json --layout Portrait --start 00:00:03 --pause-at 00:00:03
```

In the reopened Portrait view the title is near the bottom. Switch to
Landscape to see its earlier position. `validate` reports both placements
under `resolved.layouts`. `explain` uses the project's default layout unless
`--layout NAME` selects another saved ID.

Close the player. Run the glossary review and apply the supplied patch for
the first suggestion. The patch expects revision 3 and produces revision 4.
For additional corrections, save selected `operation` objects from the
suggestions into a patch with the report's `expected_revision`. The original
SRT stays intact. If `patch` returns `stale_revision`, the project and source
files retain their bytes. Run `validate` and `suggest-captions` against the
current project, check each selection against the current cue, and dry-run
the updated patch before applying it.

```sh
freej edit suggest-captions project.json --attachment keynote-captions --json
freej edit patch project.json --patch caption.patch.json --dry-run --json
freej edit patch project.json --patch caption.patch.json --json
freej edit explain project.json --frame 325 --json
freej edit play project.json --layout Portrait --start 00:00:13 --pause-at 00:00:13
```

Read “BIP SHRINCS and BIP SHRINCS.” at the pause and switch to Landscape to
see the same frame without captions. The working edit consists of the
saved JSON files and source assets. Playback needs only FreeJ and the local
files and creates no intermediate movie.

### Playback controls

Press Left at the 13-second pause to revisit Sequence `00:00:08.000`
and Source `01:36:05.000`.

| Key | Action |
| --- | --- |
| Space | Pause on the displayed frame or resume. At the end, replay from the beginning. |
| Left | Go back five sequence seconds and retain the current play or pause state. |
| Right | Advance one frame while paused. |
| L | Switch to the next named layout. |
| R | Reload the saved project and local inputs at the playhead. Named layouts also have a **Reload** button. |
| N | Open **Add note** on the paused frame. |
| A | Open **Approve layout** when a named layout is paused. |
| Tab, Enter | Move focus through the available review controls and activate the focused control. |
| Q or Escape | Close the window. |

After saving an edit, press R or activate **Reload**. FreeJ validates a new
composition and master mix before replacing either. It preserves the selected
layout, sequence position and playing or paused state; a shortened edit clamps
to its last frame. A missing selected layout is reported without replacing the
loaded edit: switch to a surviving layout and reload again. Invalid JSON or
unavailable inputs leave the last loaded picture and mix usable.

The window identifies the reloaded revision, or the revision retained after a
failure. Notes and approvals use the loaded document and opened inputs, rather
than a newer file that has not been reloaded. Save local media by replacing the
file atomically when keeping an older review open; modifying an opened media
inode in place can invalidate its existing input verification.

`--start` and the optional one-shot `--pause-at` select the frame containing
the requested time. `--layout NAME` selects a saved layout ID at launch.
Without that flag the saved `default_layout` is used. With `--timings`, stderr reports command entry to first
presentation and Left-key handling to presentation of the sought frame.
Startup includes sequence validation, source indexing, device setup and
preparing the timeline's master mix. A fresh process reloads the saved edit.

### Save and share a review note

Pause on the frame you want to discuss and choose **Add note** or press N.
Type your comment, then choose **Save note** or press Enter. Press Escape to
cancel and return focus to the previous control. While typing, Space, Q and
the arrow keys stay with the text field. The confirmation shows the note ID
and the revision you were watching.

```sh
freej edit notes project.json --json
freej edit note project.json --id note-1 --json
```

FreeJ writes a UTF-8 JSON sidecar named `PROJECT.notes.json` beside the
project. Copy it with the project and its relative assets to share the notes.
The sidecar stores an ordered `notes` array with format `freej-review-notes`.
Each entry has a stable local `id`,
`text`, and the original `position`. The position records the sequence and
layout IDs, frame, rational Sequence and Source times, the active video clip
occurrence and stream when present, and IDs for active titles and visible
caption cues. Source and occurrence are null on a title without video.
`revision.number` is the loaded edit counter and `revision.project_sha256`
identifies the loaded project's canonical JSON. Saving a note leaves the
project bytes and edit counter unchanged, even after another editor has
saved a newer revision.

Reopen a note with `freej edit play PROJECT --note ID`. The player pauses in
the saved layout and shows the original position and revision above the
current Sequence and Source footer. In the watched revision it opens the
exact recorded frame. On a newer revision it looks for the same clip
occurrence at the stored source time or the same title cue at its original
offset, and opens the frame containing that moment.

If the original layout was deleted, select a layout with `--layout NAME`.
When a different clip occurrence covers the source time, the JSON error
lists candidate frames. Use `--note ID --frame N` to choose a frame
explicitly. Combine it with `--layout NAME` to choose a different layout.
The saved note keeps its original coordinates in every case.

### Approve a named layout

Pause while watching a named layout and choose **Approve layout** or press A.
Check the layout and revision in the confirmation, then choose **Confirm
approval**. Escape cancels. An approval refers to the loaded sequence and
layout, even if another editor has since saved a newer revision.

```sh
freej edit play project.json --layout Portrait --start 00:00:13 --pause-at 00:00:13
freej edit review-status project.json --json
```

In the status response, each layout has a `status` of `approved`, `pending` or
`unverified`. An approved layout has a matching `approval_id`. Earlier
approvals for other input versions of the same layout appear under
`earlier_approval_ids`. The top-level `approvals` history includes approvals
for layouts that were removed. Changed assets can leave a layout pending
even when the revision number on disk is the same. Reopen the project if
the player reports an uncertain input.

On the first approval, FreeJ upgrades the sidecar from version 1 to version
2 and preserves its notes. Each approval stores a local ID, sequence and
layout IDs, the loaded revision, `watched_sha256` and the UTC `approved_at`
time. Confirming the same watched layout again returns the original record.

### Hand off a reviewed revision

At the Landscape pause in the keynote walkthrough, switch to Portrait and
leave the note “move caption down.” The note belongs to revision 2, frame 325,
Sequence `00:00:13.000`, Source `01:36:10.000`. Share the edit directory
with its project, scene, source files and `project.json.notes.json` sidecar.
Keep the asset paths relative when copying the folder to another machine.

The receiving editor moves the `caption-region` below the slide and saves
the title placement and first caption correction from the walkthrough. To
return to the original note on the current revision, run:

```sh
freej edit play project.json --note note-1
```

Confirm the remapped Portrait frame and compare the old and current
revisions shown in the window. Choose **Approve layout**, then **Confirm
approval**. Query the saved status:

```sh
freej edit review-status project.json --json
```

| Observation | Short fixture example |
| --- | --- |
| Baseline in the note | `revision.number: 2`, project SHA-256 `66da2f97d07eb2c1c5b509b7f037844ea83c5b795bc0043617faa8a10c56c386` |
| Reopened edit | `revision.number: 4`, project SHA-256 `dc47cb2b5968c1fb0e6623924f0cc41efa210e699650bdec98ec8b6b0db3ce45` |
| Approval | `approval-1` for Portrait in revision 4. Landscape is pending. |
| History after another edit | Save revision 5, then query again. Portrait is pending and `earlier_approval_ids` contains `approval-1`. |

Compare the `watched_sha256` for the layout with the approval's value. That
digest also reflects the inputs used for the watched layout. Keep the saved
sidecar when a later edit needs new approval.

The repeatable short test is `edit-keynote-handoff` in CTest. Its optional
`--output` directory retains the two project revisions, screenshots, note
and approval status, PCM comparison and final-frame checks. Use the
[long-form profile](#measure-long-form-review) to measure startup and seeking.

### Measure long-form review

To profile a 30:02.6 sequence, generate the long fixture and run the window
test against a Release build. The 29:57.6 recording starts at Source
`01:36:02` and uses inter-frame H.264 at 5 fps with lossless 8 kHz speech.
The sequence runs at 25 fps with 48 kHz mono output.

```sh
python3 tests/editor/keynote_fixture.py keynote-long --long
freej edit play keynote-long/finished.json --layout Portrait --start 00:30:02
python3 tests/editor/test_play_long.py /path/to/freej --fixture keynote-long --repeats 3 --output long-profile
```

`long-profile/profile.json` records each fresh process, its peak RSS and the
displayed Sequence and Source endpoints. Each group starts with an advisory
eviction of the recording's pages and two runs that preread the recording.
When available, `fincore` measures resident media bytes before launch.
Use that observation to label candidate runs. If residency is unavailable,
record the eviction request and leave cold-cache residency unverified. Report
startup and five-second Left-key seek latencies separately. The player timings
attribute work such as validation, index, audio and hashing; some stages are
nested. The tester records launch-to-window and keypress-to-window latency
from the host clock and per-process peak RSS. Report the recording's actual
size and the mixer, source window, decoder block and reader cache PCM counters
with the timing measurements.
Use `--baseline` for the older player whose live mix exceeds the tap budget.

In the original Release static measurement, the playing title never appeared.
The 48 kHz master tap requested 346,099,200 bytes and exceeded its 256 MiB
limit before SDL presented a frame. Median elapsed time to failure was 638 ms
before instrumentation and 637 ms with instrumentation. Of the latter run
group's median 537 ms project load, video indexing accounted for 302 ms
(8,988 pictures), audio decoding for 167 ms (14,380,800 source samples and
57,523,200 bytes of materialized PCM), and media hashing for 26 ms. Median
process peak RSS was 73,340 KiB. These stage times are nested in the load.

Opening the original player paused at Sequence `00:00:03` bypassed the first mix and showed
the title in 565 ms. From a paused start, Left reached `00:00:08` from
`00:00:13` within speech, `00:00:03` from `00:00:08` across the cut, and
`00:29:57` from `00:30:02` near the end. Median keypress-to-window-label
latency was about 22 ms in each case on the same host. These observations
measure paused picture seeks. Playing from the speech and end positions
also stopped at the tap limit.

On the same host, the range mixer displayed the playing title in a median
562 ms with 54,284 KiB peak RSS. Playing from Sequence `00:30:02` reached the
last speech frame at `00:30:02.560`, Source `02:05:59.560`. Left took 31 ms
to display the frame five seconds earlier. The final 10.6 seconds yielded
508,800 device sample frames matching an independent source decode within
0.000001 full scale. At 18, 180 and 1802.6 seconds of sequence duration,
the same speech position used 65,536 bytes of mix taps, at most 2,740 bytes
of requested source PCM and 6,912 bytes of cached source frames. The largest
conversion block was 2,304 bytes. These numbers exclude SDL, video frames
and timestamp indexes.

Run `python3 tests/editor/test_play.py /path/to/freej` to repeat the window
and audio checks on Linux with Xvfb, libXtst and FFmpeg. The test samples the
window pixels and clock, sends keyboard events and compares the SDL disk
device's PCM with the original speech. Add `--portrait --evidence-dir NEW_DIR`
to keep the framed window captures, native cut snapshots and timing logs.
Use `--layouts --evidence-dir NEW_DIR` to capture both layouts and the PCM
comparison through a switch.

## Agent and scripting entry points

The `freej` skill covers live shows, scripting, and saved edits. For editor
work, use it to create a sequence from local media, automate effects, and
audition cuts. The checkout and static release include it under
`.agents/skills/freej`.
To use it in another agent workspace, copy the complete skill folder from
an installation or a static release and put the FreeJ binary on PATH.
A normal installation places it in `share/doc/freej/skills/freej`.

Run `freej edit schema --json` to list the built-in contract names or
`freej edit schema sequence --json` to retrieve a JSON Schema in the
`schema` result field. These contracts come from the same source documents as
the SDK. Validate the actual project to check its media, timing and installed
providers. The skill's Python helper exposes all JSON editor commands and
preserves structured errors for caller-side recovery.

`freej edit validate PROJECT` prints a short YAML summary.
Add `--json` for the full JSON report. Files ending in `.yaml` or `.yml` use the
same project fields and media checks as JSON. See the
[editing tutorial](editing-guide.md#project-files-and-command-output) for an example.

## Export one RGBA frame

Use a saved version-2 sequence and specify the alpha association explicitly.

```sh
freej edit frame sequence.json --time 7/48 --alpha straight -o overlay.png --json
freej edit frame sequence.json --frame 15 --alpha premultiplied -o overlay.rgba --json
```

`--time` samples the sequence at the exact requested rational time in
seconds, including times between output ticks. `--frame` selects the start
of that output tick. Select a saved design with `--layout NAME`. Gaps and
uncovered canvas are transparent. PNG uses straight alpha, and raw RGBA8
supports straight and premultiplied alpha. The report gives the dimensions,
row stride in bytes, actual sample time, and alpha association. The output
must be a new local file.

## Shareable SDR delivery

The installed `editor/demo` directory contains the River at dawn interview
recipe, its media and a compact CLI reference. The same files are in
`doc/editor-demo` in the checkout and `examples/interview` in a static release.

The Linux compatibility package provides `webm-sdr`, an 8-bit VP9 4:2:0 and
48 kHz Opus preset. Run `freej edit capabilities --json` to see the loaded
FFmpeg version, encoder names and muxer availability. The packaged static
profile supports the Matroska FFV1/float32 PCM `reference` preset. A preset
missing from the loaded runtime returns `unavailable_capability` at
`/preset` before opening the project. Validate a known preset with
`freej edit validate PROJECT --preset webm-sdr --json` to check the resolved
project against its limits.

WebM accepts even canvas dimensions from 2 to 1920 pixels per side, 1 to 60
pictures per second and up to 300 seconds. A project with audio requires a
48 kHz mono or stereo mix. Version 1 audio must already be 48 kHz. Video-only
projects omit the audio stream. The VP9 encoder uses constant-quality mode
at CRF 20. The Opus encoder uses 20 ms packets and 96 kb/s for mono or
160 kb/s for stereo. Rendering stages the file beside its destination and
publishes it only after successful drain and input identity checks.

FreeJ converts the selected SDR stream's range and matrix into full-range RGB
for composition, then encodes limited-range BT.709 matrix YUV. An untagged
YUV input is treated as limited-range BT.601. Untagged primaries and transfer
are treated as BT.709. The preset preserves one common primary/transfer
pair across participating clips and writes both tags. Supported primaries
are BT.709, SMPTE 170M and BT.470BG. Supported transfer curves are BT.709,
SMPTE 170M and sRGB. PQ, HLG, higher bit depths and mixed primary/transfer
pairs need conversion to a common SDR format before delivery. A version 1
project uses the source raster, materializes quarter-turn rotation and tags
the resulting sample aspect ratio. A sequence applies source aspect and
rotation when fitting its clips to its square-pixel canvas.

## Verify the delivered file

`freej edit verify PROJECT OUTPUT --json` decodes the published file and
reports its SHA-256, actual container and stream properties, requested and
decoded rational clocks, decoded first and last RGB frame digests, exact
audio sample count and Opus pre-skip and final discard. Files made by a
full `render` carry a digest of the canonical project and its resolved
assets, fonts and effects. The report lists these identities and checks them
against the supplied project. Earlier untagged outputs and clip-range
previews need a full render for verification.

The verifier checks picture timing within one Matroska or WebM millisecond
tick. Audio timestamps have the same container quantization, and decoded
sample counts use the exact sample grid. WebM's container duration may
include the last partial Opus packet before discard. Decoded stream ends,
clock offsets and a 10 ms audio envelope alignment estimate are reported
separately. The audio alignment estimate is null when the material lacks
a distinct correlation cue. For WebM, the verifier compares the luma of
each decoded picture against the corresponding composed frame using up to
8×8 tiles. It flags a frame if the area-weighted average of the tile mean
differences exceeds 16 levels on the 8-bit scale. It also measures the
timing of a distinct full-picture luma pulse when both versions contain
one, with the picture cadence and timestamp quantum setting the time
resolution. The picture cue and the combined audio-minus-picture content
lag are null for steady or ambiguous pictures. The report counts black
and silent spans against the composed timeline, including intentional
gaps. The reference preset checks decoded RGB and PCM bytes against the
composition.

The WebM default target `web` requires integrated loudness of −16 ±2 LUFS
and true peak at or below −1 dBTP when audio is present. Select
`--target technical` to measure without a loudness or peak limit, as the
reference preset does by default. The meter handles 48 kHz mono or
stereo, using 400 ms windows with 100 ms hops and 4× true-peak interpolation.
Silent material and audio shorter than a complete gating window have no
integrated loudness reading. The report also includes the sample peak.
[ITU-R BS.1770-5](https://www.itu.int/rec/R-REC-BS.1770-5-202311-I/en)
Verification returns 2 for a failed check, with `error` for invalid input or
an `issues` array naming the affected property and first observed time
where applicable. Reference verification accepts rasters up to 4096 pixels per
side. Duration, frame count and file size are no longer rejected at 300 seconds,
18,000 pictures or 2 GiB. Counts, sample clocks and file offsets use checked
signed 64-bit arithmetic; these arithmetic bounds are not a claim that every
representable delivery has been tested. The separate `webm-sdr` encoder limits
above still apply, including its 300-second and 1920-pixel limits.

Verification decodes delivery pictures and PCM blocks sequentially and composes
bounded audio windows. Each decoded PCM block and composed PCM window is limited to
64 MiB; an unusually low picture cadence can exceed the window budget. Use a
higher cadence when `/audio` reports that limit. The source indexes and project
metadata still grow with the number of source frames, clips and assets. Memory
also depends on raster size and active layers.

Exact loudness gates, audio envelopes and picture-cue records use anonymous
temporary files with fixed memory caches. Allow a writable temporary directory
and approximately 1.7 KiB per second of audio plus 56 bytes per WebM picture for
these analysis records, in addition to the source and delivery files. `TMPDIR`
selects the directory; unavailable scratch storage reports
`/verification/storage`. Records are removed automatically on close.

Run the registered `edit-verify-long` test for duration, frame-count, 4K and
memory-growth checks. Its real payload above 2 GiB is opt-in:

```sh
FREEJ_VERIFY_LARGE_FILE=1 ctest --test-dir "$B" --output-on-failure -R '^edit-verify-long$'
```

That case requires at least 4 GiB free scratch storage. It renders eight-channel
192 kHz float PCM with a small FFV1 picture, verifies the complete file, then
corrupts a PCM packet beyond 2 GiB and requires a late content failure. Without
the flag or storage, the report explicitly records the case as skipped. Other
long-form cases still run. Reports retain sizes, decoded counts, duration,
per-process peak RSS and host storage information; successful fixture payloads
are deleted rather than copied into evidence.

Measured coverage on 2026-12-08 used x86-64 GNU/glibc Release builds with GCC 12:
the compatibility and strict-static native profiles, on a host with about 62 GiB RAM,
no cgroup memory ceiling and approximately 216 GiB free scratch storage. These
are repeated-picture/silent-audio reference fixtures, including a titled keynote,
rather than a claim about every codec or layer count. Peak RSS below is Linux
`wait4` process high-water memory in KiB, including process launch and source
validation. All six deliveries passed in each profile with no skipped case.

| Fixture | Canvas | Seconds | Pictures | Audio sample frames | File bytes | Compatibility RSS | Static RSS |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Keynote | 96×64 | 2 | 2 | 96,000 | 387,652 | 28,076 | 21,872 |
| Keynote | 96×64 | 20 | 20 | 960,000 | 3,866,284 | 29,672 | 21,872 |
| Keynote | 96×64 | 301 | 301 | 14,448,000 | 58,173,282 | 29,744 | 21,872 |
| Frame count, 240 fps | 16×16 | 76 | 18,240 | None | 1,794,194 | 25,288 | 21,872 |
| 4K | 3840×2160 | 0.12 | 3 | None | 14,579 | 363,624 | 352,564 |
| Large payload | 16×16 | 351 | 351 | 67,392,000 | 2,156,719,111 | 64,484 | 49,860 |

Keynote audio is 48 kHz mono; the large payload is 192 kHz, eight channels.
The fixed-canvas 2/20/301-second RSS spread remained below 2 MiB in compatibility
and was unchanged at the reported process high water in static. The test allows
a 32 MiB spread and a 128 MiB peak for those keynote cases; its 4K and large-file
budgets are 1 GiB and 256 MiB respectively. It also rejected a picture changed at
300 seconds and PCM changed at byte 2,156,718,352, reporting the latter in the
350-second picture interval. The large-file result is a real decoded PCM
payload, not padding added to a small delivery. These native GNU/glibc results
are separate from the source-built SpiderMonkey musl build/smoke gate.

## Timeline and project commands

Interactive movie playback uses `freej --scheduler live clip.mov` or
`freej --scheduler timeline clip.mov`. Existing invocations and native `Context`
entry points default to live. Live keeps independently paced layers and presents
the latest available picture. Timeline selects one local regular movie at its
native dimensions, uses `-f` as its rational output cadence (25 by default), and
waits for the completed picture/PCM interval before presenting. Its presentation
uses the existing FPS/display clock; slow preparation never skips timeline ticks.
SDL and software screens consume the same native raster. Timeline playback ends
at the movie's displayed EOF. The prepared PCM remains available to in-process
consumers; these startup controls do not add an audio-device output route.

Policy belongs to the owning playback session and is immutable after startup.
Live camera/device inputs, multiple independently paced layers and Processing
shows require live. A timeline startup may load a JS controller script, but
adding live layers produces a capability error instead of silently ignoring
them. The saved project format continues to exclude scripts.

To roll back, stop playback, then launch `freej --scheduler live clip.mov` with
the same movie, or resume the original live-show command. No preference is
persisted and no media/project is rewritten. Session shutdown releases clocks,
jobs, leases and native controller registrations. Existing live exit status and
JS/controller behavior are retained; completed timeline playback returns zero.

Every command result is one JSON object on stdout. FFmpeg diagnostics go to
stderr. Success has `ok: true`; errors have `ok: false` and an `error` containing
`code`, `field` (a JSON Pointer where applicable) and `message`. Invalid input
returns 2. Unexpected internal failures return 3. Distinct codes include
`invalid_request`, `invalid_json`, `unsupported_version`, `media_error` and
`unavailable_capability`. No output media is created by probe or validate.

Probe lists **all** container streams with stable stream IDs, absolute stream
indices, decoder availability, original time bases and starts. Video metadata
includes dimensions, sample aspect, display-matrix rotation in degrees
counterclockwise and color range/matrix/primaries/transfer. Unknown values stay
explicit. Audio includes source rate, channel count and codec padding metadata;
no audio streams means absent audio. Asset identity is SHA-256 of the file bytes.
A requested frame range returns actual decoded presentation-order indices,
original PTS and displayed intervals on the source clock. It does not derive
positions from a floating frame rate. A source without exact timestamps or a
known last-frame duration is an unavailable capability for exact editing.

The installed `editor/editor-project.schema.json` describes version 1, with a
matching `editor/editor-example.json`. Copy the example beside your own asset
and adjust its geometry, cadence, stream indices and range using probe.
The example's `interview.mov` is a placeholder for your local asset.

Version 1 has one asset, one video track and one clip. Entity IDs are globally
unique, nonempty strings; clip references resolve by ID. Asset paths resolve
relative to the project file, even when the process runs from another directory.
Only local regular files are accepted and FFmpeg protocols are restricted to
`file`. Unknown fields, duplicate JSON object keys and unsupported versions are
rejected. Documents are limited to 4 MiB and 64 nested JSON values.

`video_stream` and `audio_stream` are absolute container indices. `audio_stream:
null` explicitly omits audio; selecting a nonexistent stream is invalid, and
selecting a stream whose decoder is missing reports an unavailable capability.
The output audio sample rate and canvas dimensions are explicit.

All rational values use integer `num` and positive integer `den`; cadence is
pictures per second (maximum 240). Frame ranges are half-open presentation-order
indices: `[100,150)` contains 50 source pictures. Time ranges use `unit: "time"`
and rational `start`/`end` in **original source seconds**, preserving stream
offsets. They must be nonempty and within the displayed source intervals.
Validation returns the unchanged declarative document and resolved identity,
first/exclusive-end frame, start/end and duration. The schema describes shape;
the CLI also checks stream availability, references, ranges and rational bounds.

`explain --frame N` addresses a zero-based **output** frame. Output tick N starts
at the rational time N/cadence and ends at the next tick, clipped to the project
duration. Its picture is the source presentation interval containing that start
time. Low-rate/VFR pictures are held until the next output tick selects a new
source picture; a source interval shorter than the output cadence may receive no
output sample. Source picture count and output frame count are reported
separately. Time-entry boundary holds are intersected with the requested source
interval, and validation reports both clipped boundary holds.

The explanation identifies the asset digest, clip, original source frame/PTS/time
base, selected hold, output interval and a SHA-256 of decoded RGB24 pixels. The
picture is actually decoded after seeking to an earlier random-access point,
draining/reordering as needed and matching the linear presentation index.
`video.seek` records the requested seek PTS, first decoded PTS and decoded frame
count. RGB conversion uses bit-exact bicubic conversion. This is a source picture
diagnostic; canvas transforms are applied by the later composition path.

Audio explanations contain an exclusive output sample span and source PCM spans
with original decoded PTS/time base, decoded-frame sample offset, source sample
indices, first/last channel values and canonical interleaved float32 little-endian
PCM hashes. A delayed stream has no source span before its audible start; that
uncovered output interval is silence. Codec skip/discard metadata is consumed
once and reported explicitly. Continuous audio packet clocks coarser than one
sample are reconstructed from sample counts when PTS differs by at most one
container tick; larger jumps retain gaps. Sample-resolution clocks retain even
one-sample discontinuities.

The output-rate sample grid retains the selected stream's rational start. A
boundary at source time T uses ceil((T - audio_grid_origin) * output_rate).
Output sample indices subtract the same absolute position at the clip start.
Adjacent cuts consequently share a boundary instead of separately rounding up
their durations. `first_sample_phase` reports the sub-sample offset between the
requested cut time and its first sample instant. Output sample count is the
difference of these absolute boundaries. For example, 30 frames at 30000/1001 fps
and 48 kHz contain 48048 samples, including when cut into [0,13) and [13,30).

## Lossless reference extraction

Reference rendering uses a per-context composition request containing the saved
revision, seek epoch, output frame, rational output interval and exact audio
sample span. The serial engine scheduler resolves every participating source
and parameter snapshot before preparation, holds immutable contributions, and
composites views in their declared bottom-to-top order. Presenting a second
software viewport consumes the same completed request without advancing its
sources. Output time in seconds is supplied separately from original source
time to temporal filters. Picture generations describe storage lifetime only.
The installed project format remains single-clip; the engine's contribution
interface supports multiple sources and views without expanding that format.

Preparation admits one request per context, with no pending-request queue.
Independent sources use at most the configured worker count (render uses four;
the serial reference uses one). A busy context returns explicit backpressure.
Completed ticks held by consumers count against a configurable lease limit
(eight by default); capacity errors leave those immutable ticks intact.
Each contribution carries the complete request identity and matching PCM span.
Composition and PCM mixing use declared source order, regardless of worker
completion order. Export reads both picture and PCM from that completed tick.

Cancellation is cooperative: blocking source adapters must observe the stop
token and preparation deadline, and all admitted workers settle before an
evaluation returns. The local-file adapter checks decoded packets/frames and
uses FFmpeg's interrupt callback. Scheduler waits hold no layer, list or JS
locks. A seek or failed partial preparation invalidates temporal history;
stateful sources reset and replay from frame zero using the rational evaluator,
with a replay-count limit and the same deadline. Stateless file decoding resets
its held-picture cache and seeks from a known decoder access point.

Missing input defaults to an explicit gap or EOF error. An engine source may
declare transparent picture/silent audio gaps or an EOF picture hold; a hold
requires a preceding completed picture in the same continuous epoch. The
single-clip file project retains its existing strict displayed-interval checks
and delayed-audio silence. Live devices continue on the existing live policy.

Both Linux profiles built with the current movie SDK recipe provide Matroska,
FFV1 level 3 and interleaved IEEE float32 little-endian PCM. Render reports JSON
on stdout; `--json` is optional for this command. No external encoder process is
started. Both profiles include the `ffv1` and `pcm_f32le` encoders, the
`matroska` muxer and libavfilter's audio limiter. Compatibility also includes
VP9 and Opus encoding for WebM delivery.

The reference format is an 8-bit SDR source picture converted to the evaluator's
canonical RGB24 raster, stored losslessly as FFV1 BGR0 with square pixels.
PCM preserves the evaluator's decoded float32 channel samples exactly. The
fixture format uses RGB24 source pictures and 48 kHz signed 16-bit PCM, whose
samples are exactly representable in float32. Source decoder/color conversion
precedes the lossless reference codec. Canvas dimensions must match the source;
rotation, non-square pixels, HDR and greater-than-8-bit sources fail with a
capability error. The selected source audio rate must match the declared output
rate, with 1–8 channels. Resampling and canvas transforms belong to later
composition/mixing features. `audio_stream: null` produces a video-only file.

Output pictures use the same tick resolution as explain, and PCM uses the same
absolute sample boundaries and retained phase. Missing source samples become
silence. Encoder clocks preserve rational ticks internally; Matroska's pinned
muxer stores timestamps in milliseconds. The JSON result discloses this quantum.
Independent verification allows up to one millisecond of container timestamp
rounding while requiring exact frame and sample counts/bytes. A final picture
interval below that precision, or a rational clock outside the encoder's integer
bounds, is rejected rather than silently extended.

Render writes a private sibling `.NAME.freej-*` file and drains/closes both
encoders and the muxer before publishing with an atomic rename. It verifies the
source digest again before publication. Bad destinations, source/project aliases,
capability failures and errors leave an existing destination intact. The CLI
handles SIGINT/SIGTERM by cancelling and removing its temporary file; the
in-process API accepts a cancellation callback without installing signal
handlers. Cancellation is checked again after the completed file is synced and
closed. The final publication decision briefly blocks SIGINT/SIGTERM and checks
already pending signals before admitting the atomic rename. Signals arriving
after that decision are deferred across publication; a committed delivery is
reported as successful. An untrappable termination can leave an unpublished sibling temporary
file. Publication replaces the destination with a completed private-mode file;
it does not preserve the old file's mode or owner.

Tests declare `/usr/bin/ffmpeg` and `ffprobe` as test-only tools for independent
fixture generation/decoding; they are never runtime editor dependencies.

## Version 2 sequences

`editor/editor-sequence.schema.json` and `editor/editor-sequence-example.json`
describe the sequence format. Version 1 keeps its existing extraction behavior.
A version 2 clip selects one stream on a video or audio track. Audio clips are
independent of picture clips: separate source trims and rational `at` placements
express J/L cuts without altering media. Times use seconds on the original source
clock; video also accepts presentation-order frame ranges. All intervals are
half-open. The project begins at zero. Its default end is the latest clip
end. The output sample grid starts at zero. Gaps have a black canvas and
silent audio. Titles, geometry cues, layout artwork and effects can still
draw on the canvas.

For a sequence made entirely from saved visual layers, set `assets`,
`tracks` and `clips` to empty arrays. FreeJ uses the latest title or selected
geometry cue end as the sequence duration. Set a positive rational `duration`
for still layout artwork or to set the end explicitly. For example, at 24 fps,
`"duration": {"num": 1, "den": 24}` exports one frame. An explicit duration
must cover all clips, titles and bound geometry cues.

Tracks compose bottom to top in array order. Within a track, clips compose in
document order, with later entries on top. At each output tick, video holds the
source picture whose displayed interval contains the requested source time.
`fade_in` and `fade_out` are nonnegative rational durations within the trimmed
clip. Their sum cannot exceed its duration. Alpha is elapsed/fade-in or
remaining/fade-out, otherwise one. A dissolve overlaps an opaque outgoing clip
with an incoming clip whose fade-in equals the overlap. For a fade to black,
use fade-out with no picture below. No source frames are consumed outside the
declared trim. Validation rejects ranges and transitions beyond source handles.
Reports preserve source digest, stream, original frame/PTS, trim and remaining
video handles. Explain lists every active picture and audio sample span.

Video transforms crop in decoded source pixel coordinates, correct source pixel
aspect, apply the source display matrix plus explicit counterclockwise quarter
turns, then center the image on the common square-pixel canvas. `fit` preserves
the whole crop; `fill` crops its centered excess. Sampling chooses the nearest
source pixel at each destination pixel center. Uncovered pixels reveal lower
layers. Compositing interpolates SDR RGB code values with exact rational alpha,
rounding each component to nearest integer (halves upward). HDR and unsupported
display matrices are capability errors. There is no linear-light grading or
color-primary conversion in this format.

A sequence may reference a static Clay scene through `"layout_scene":
"layouts/portrait.json"`. FreeJ resolves the scene path from the saved project
and resolves the scene's artwork and fonts from the scene directory. The scene
dimensions must match the sequence canvas. Set `"box": "stage"` inside a video
clip's `transform` to select the scene element whose ID is `stage`. The named
box must have positive dimensions and lie entirely within the canvas. During
the bound clip's interval the scene artwork sits behind the video tracks.
Choose `"fit": "fit"` to show the whole picture inside the box. A `"fill"`
transform crops the picture to fill the box. Both modes clip painting at the
rounded box edges. Set `"sampling": "lanczos"` in the video transform for
Lanczos resizing of the fitted picture. The default `"nearest"` uses nearest
pixel-center sampling. Audio clips keep a null `transform`.

`freej edit explain project.json --frame 125 --json` reports each active
picture's named box and its `x`, `y`, `width` and `height` in
`video[].destination`. These values are in square canvas pixels measured from
the top-left corner, before raster rounding. An unbound clip reports
`"box": null` and the full canvas rectangle.

For a sequence with named layouts, set `layouts` to an array of entries with
unique `id` values and set `default_layout` to one of those IDs. Each entry
supplies its own `canvas` and can supply a `layout_scene` at that size.
Declare the assets, ordered tracks and clips, title cues, cadence and audio
mix once at the project level. Keep the top-level `canvas`, `layout_scene`
and video `transform.box` fields for the implicit single-layout form.

```json
{
  "default_layout": "Landscape",
  "layouts": [
    {"id": "Landscape", "canvas": {"width": 1920, "height": 1080}},
    {
      "id": "Portrait",
      "canvas": {"width": 1080, "height": 1920},
      "layout_scene": "portrait-layout/scene.json",
      "clip_placements": [{"clip": "Slide", "box": "stage", "sampling": "lanczos"}],
      "title_placements": [{"title": "opening", "x": 60, "y": 1530}]
    }
  ]
}
```

In this excerpt, `Slide` and `opening` are stable video clip and title IDs.
An entry in `clip_placements` can set a named box, a sampling mode or both.
Without a box the destination is the full canvas. Without a sampling override
the video clip's `transform.sampling` applies. A title placement overrides its
resolved transform's `x` and `y` offsets in canvas pixels. Its cue times and text
stay shared. A title with an anchor applies the offsets relative to that
anchor in the layout's safe area.

`freej edit validate keynote-review/layouts.json --json` lists each canvas,
video destination and measured title in `resolved.layouts`. Explain and render
use the project default. Move or trim the shared clip once to update both
layouts. A split copies its placement to the new clip ID in each layout.

Audio samples use interval hold when source and output rates match, preserving
fractional source trims. Differing rates use linear interpolation on timestamped
source PCM. Fades are linear; summation is float32 without normalization or a
limiter. Explain reports first/end sample indices, source time, fade endpoint
gains and track settings. Named taps and mix controls are described below.
Render and preview consume this same evaluator and verify all participating
asset digests again before atomic publication.

## Audition and revise a cut

```
freej edit preview project.json --around incoming-clip -o audition-a --context-frames 12
freej edit patch project.json --patch move.json --dry-run --json
freej edit patch project.json --patch move.json --json
freej edit preview project.json --around incoming-clip -o audition-b
```

`--around` names a stable clip ID in a version-2 sequence. Its start must fall
inside the project, after the first output tick. The command creates a new
immutable directory containing `preview.mkv`, paired `frame-N.bmp` stills,
`contact-sheet.html` with frame numbers and absolute rational timestamps, and
`preview.json` with source explanations and sample/frame ranges. The same
evaluator prepares the stills, preview and full export. Preview timestamps start
at zero in the media file; reported frame/sample indices retain project time.
The requested context (1–250 frames, default 12) surrounds the picture cut and
nearby audio starts/ends, including each side of a J/L cut. At most 64 boundaries
are admitted per bundle. Use separate directories for A/B alternatives; an
existing bundle is preserved. The complete bundle is published in one directory
rename. Handled failures remove staging artifacts. An untrappable termination
can leave an unpublished staging directory.

A patch uses `editor/editor-patch.schema.json`. For example, at 25 fps this moves
an incoming clip from 1 second to 27/25 seconds, two frames later:

```json
{"format":"freej-edit-patch","version":1,"expected_revision":1,
 "operations":[{"op":"move","clip":"incoming-clip","at":{"num":27,"den":25}}]}
```

`move` sets the absolute project placement. `trim` replaces the source `range`
using the sequence's frame/time range syntax. `split` takes an absolute project
`time` strictly inside the clip and a fresh `new_clip` ID for its right half.
The left half keeps the original ID. Source handles and geometry are preserved;
outer fades remain at the outer edges. A split inside an existing fade is
rejected if either resulting half lacks its fade handles. `restore_split` is
the generated inverse operation, requiring adjacent matching stable IDs and
contiguous source/timeline ranges.

When applying a patch, the command locks `.PROJECT.freej-lock`, rereads the saved
revision under that lock, validates every operation, and publishes one complete new project via a
synced sibling temporary file and atomic rename. The persistent lock file must
remain in place so cooperating writers share one lock across project renames.
Project symlinks are rejected. Assets are read only. The lock coordinates CLI
writers using the same canonical project path; external writers must honor it.
The new project file has private permissions and normalized JSON formatting.
Atomic visibility does not promise persistence through a filesystem/power loss.

Dry-run returns the predicted new project, conservative half-open affected
frame/sample ranges and an `inverse` patch. It creates no project lock or
analysis cache.
The same prediction is returned by a successful apply. Revision numbers increase
by one, including when an inverse restores the previous timeline. Save the
returned `inverse` as a patch file and apply it against its expected revision.
Every request checks `expected_revision`; stale requests and repeated retries
return `stale_revision` without applying twice. From two competing writers on
one revision, one publishes and the other must reread and revise its request.
Any invalid operation leaves the entire original project intact.

Design and sound patches also use version 1. `add_title`, `update_title` and
`remove_title` target `id`; add/update carry a complete `value` using the title
schema, including the same `id`. The same forms exist for `_effect` and
`_reaction` using the sequence effect and audio reaction schemas. Updates replace
the whole entry, so copy fields you want to retain. Adds require a fresh ID;
updates and removals require an existing ID. `add_*` appends by default, or accepts
`before` with an existing sibling ID to preserve compositing/effect order.

`add_title_placement`, `update_title_placement`, `remove_title_placement` and the
corresponding `_clip_placement` forms target a named `layout` plus the title or
clip `id`. Their `value` is the complete placement entry (`title`/`x`/`y`, or
`clip` with `box` and/or `sampling`). They preserve the shared title/clip ID and
validate layout boxes and references normally. Removing a placement restores the
layout's default placement. For a sequence without named layouts, update the
title's transform with `update_title` instead.

`set_track_mix` takes `track` and a complete mix `value` for a known audio track;
null removes its optional mix and restores defaults. For example, coordinate a
title placement and a bass track gain in one revision:

```json
{"format":"freej-edit-patch","version":1,"expected_revision":3,
 "operations":[
  {"op":"update_title_placement","layout":"landscape","id":"heading",
   "value":{"title":"heading","x":40,"y":24}},
  {"op":"set_track_mix","track":"bass","value":{"gain":0.6}}
 ]}
```

Each intermediate operation must be a valid sequence: add a title/effect before
its placements/reactions; remove those references before removing their target.
Validation reuses the normal field types, effect parameter domains, mix routing
and reaction target/tap rules. No cascading removal is implied. A generated
inverse runs in reverse order and restores entry order and absent optional
collections (its `remove_*` may contain `drop_empty: true`). Keep these generated
fields when saving undo. Design/mix `affected` ranges conservatively cover the
whole sequence. All operations share the existing dry-run, stale-revision and
atomic publication guarantees; source media and fonts remain read only.

## Pinned titles and subtitles

Version-2 projects may add a `titles` array (up to 256 entries). Titles are
composited in array order above the video tracks in the normal timeline source,
including previews and in-process playback. Each title follows
`editor/editor-title.schema.json`, for example:

```json
{"id":"caption-1","text":"Été à Zürich\nÀ bientôt!",
 "begin":{"num":1,"den":25},"end":{"num":3,"den":25},
 "font":{"path":"fonts/DejaVuSans.ttf","sha256":"57f73e11f51999432bf7ab22ce55b6f945d5eca1bf824404cfa9ec2e3718c84e"},
 "size":48,"wrap_width":600,"align":"center","padding":12,
 "foreground":"#ffffffff","background":"#000000c8",
 "outline":{"width":2,"color":"#000000ff"},
 "safe":{"left":50,"top":50,"right":50,"bottom":50},
 "transform":{"x":100,"y":800,"scale":{"num":1,"den":1},"rotation":0}}
```

Times are project-relative and half-open: the example appears on frames 1 and 2
at 25 fps and disappears exactly on frame 3. Cues must fit inside the sequence.
IDs are globally unique across the project. Font paths are project-relative
local files with an exact SHA-256; no fontconfig substitution or system fallback
occurs. Rasterization consumes the exact digest-verified byte snapshot through
a memory-backed font stream; replacing the path after its read cannot change
that cue's pixels. A later project load verifies the path's current bytes again.
Missing files, mismatched digests, unsupported Unicode glyphs and invalid
UTF-8 have explicit errors. The test font is redistributable with its license;
applications must supply their own licensed font assets.

Text uses the pinned SDL_ttf/FreeType stack. `size` is pixel height; `wrap_width`
is the text raster width before padding, outline or transforms. Alignment applies
within the wrapped raster; hard newlines are retained. Padding surrounds the
glyph raster and outline. Colors use `#RRGGBBAA`. Outline is a square-radius
expansion of glyph coverage, then foreground is composited over it. Background
covers the padded rectangle. Position is the transformed rectangle's top-left;
rotation is counterclockwise in quarter turns, followed by rational scale
(1/16 through 16), sampled at nearest pixel centers. Output clips to the canvas.

`validate` returns each cue under `resolved.titles`; `explain --frame N` returns
the active cues under `titles`. `painted_bounds` is the smallest half-open
canvas rectangle with nonzero title alpha after rotation, scaling and clipping;
`unclipped_painted_bounds` retains its extent before canvas clipping. Empty
paint is `null`. `safe_overflow_edges` and `clipped_edges` identify the cue and
edges needing adjustment. Safe margins report overflow without changing layout.
Raster sizes, font digests and the exact text accompany the bounds. Bounds
describe each cue's contribution before later cues occlude it and before
post-composition effects. Text is limited
to 16384 UTF-8 bytes and each intermediate/transformed raster to 8192 pixels per
edge and 16 megapixels (32 megapixels across stored project title rasters);
larger text returns `text_overflow` before rendering.

```sh
freej edit import-srt captions.srt --json
```

The strict importer returns `cues` containing stable `srt-N` IDs, exact rational
`begin`/`end` values and UTF-8 `text`, plus the source digest. Combine each cue
with the explicit font and style fields above in `titles`. Numbered cues,
`HH:MM:SS,mmm --> HH:MM:SS,mmm` clocks, LF/CRLF and a leading UTF-8 BOM are
supported. Duplicate IDs, empty/reversed cues, malformed clocks, invalid UTF-8
and extra timestamp settings are rejected. Overlapping cues remain in file
order; no implicit translation, markup interpretation or font substitution is
performed. Font assets are protected against render output replacement.

### Attach source-relative subtitles

In a version 2 saved project, add a `subtitle_attachments` array. Use the
asset ID and its zero-based video stream index to bind the captions to that
source. Copy `source_sha256` from `edit import-srt` into `sha256`, and write
the SRT path relative to the project file. For example, an attachment entry
for video stream 0 of the `recording` asset has this shape.

```json
{
  "id": "keynote-captions",
  "asset": "recording",
  "stream": 0,
  "path": "captions.srt",
  "sha256": "<source_sha256 from edit import-srt>",
  "source_time_base": {"num": 1, "den": 1000}
}
```

Attach one SRT per asset and video stream. Write cue times on that source's
media clock, including any nonzero timestamp origin. FreeJ intersects each
cue with each matching clip's source range, then shifts the intersection to
that clip's sequence placement. Both ranges begin inclusively and end
exclusively. For example, source time 01:36:10 becomes sequence 00:00:13
when the clip starts at source 01:36:02 after a five-second title.

An SRT can contain up to 4,096 cues and 4 MiB of UTF-8 input. Each cue can
contain up to 16,384 UTF-8 bytes. The same file can cover the entire recording,
including material outside the selected source range.

`validate --json` reports the pinned digest and all imported cues under
`resolved.subtitle_attachments`. `explain --frame N --json` reports active
occurrences under `subtitles`. Each occurrence identifies the attachment,
clip and source. Its `cue` contains the stable `srt-N` ID, text and original
source endpoints. The outer `begin` and `end` are the clipped sequence
endpoints. Splitting a clip changes the occurrence's clip ID while keeping
its attachment and cue IDs. Free-standing `titles` use sequence time.

Set `subtitle_style` inside each named layout, or at the project root for a
single canvas. Use `{"visible":false}` to hide the captions. A visible
style names the Clay box and the title role.

```json
{"visible": true, "box": "caption-region", "role": "caption"}
```

In `design.roles.caption`, pin the font file and its SHA-256 digest and set
the type size, `wrap_width`, ink, line alignment and safe margins. The role
uses the same fields and palette syntax as a title. Format overrides resolve
against the layout canvas. The role's `safe` margins are measured inward
from the named box. Its default anchor is `top-center`. Concurrent captions
stack vertically in clip and SRT order, anchored as a group. Paint is
clipped to the safe rectangle when the stack exceeds its space.
Playback and render retain rasterized pixels for the active captions in the
displayed layout, up to 32 megapixels, and release them as their intervals end.
`validate` checks each caption individually. During playback, caption text uses
the pinned font bytes loaded when the layout was opened.

The generated Portrait example uses licensed DejaVu Sans at 54 px.
Its `caption-region` box begins at y=1400 with 64 px side margins, 50 px
above the text and 96 px below the safe rectangle. To typeset with
Liberation Sans, supply a project-relative font file and its digest in the
role. At 00:00:13, switch between the two layouts to inspect the same cue.
`validate` reports the layout's `subtitle_style` with its named box and safe
rectangle. `explain` reports each active cue's `visible`, `box` and
`painted_bounds`. Hidden captions retain their original source timing and text.

### Correct an individual caption

Run `freej edit validate PROJECT --json` and read `project.revision` and
`resolved.subtitle_attachments`. Copy the attachment's `id`, `sha256` and
the cue's `id` into a patch. For example, to hide `srt-1` from the generated
`keynote-review/subtitle-layouts.json`, copy the digest for
`keynote-captions` from that report.

```json
{"format":"freej-edit-patch","version":1,"expected_revision":1,
 "operations":[{"op":"set_caption","attachment":"keynote-captions","sha256":"<SRT SHA-256>",
                "cue":"srt-1","text":null,"hidden":true}]}
```

Save this as `caption.patch.json`. Preview the change in the dry-run
report, then apply it to the same saved revision.

```sh
freej edit patch keynote-review/subtitle-layouts.json --patch caption.patch.json --dry-run --json
freej edit patch keynote-review/subtitle-layouts.json --patch caption.patch.json --json
```

Set `text` to the replacement string and `hidden` to `false` to show corrected
text. Each operation sets both fields. To hide an existing correction while
keeping its text, send that replacement with `hidden: true`. Set `text: null`
and `hidden: false` to restore the original caption. To undo an edit, apply
the returned `inverse` to its expected revision.

The change follows the cue across every clip occurrence and layout. The
saved project stores the change under `caption_overrides` on its attachment.
`validate` lists the original `cues` alongside any `caption_overrides`.
`explain` preserves the original `cue` and reports the effective text and
visibility override in `caption` for an edited occurrence. The SRT stays
byte-for-byte intact. If a reimport changes the digest, review the new cue
IDs before creating new edits. To validate the old edits, restore the pinned
SRT. To attach the reimport, discard or archive the previous overrides and
confirm each correction against the new cues before reapplying it.

### Review terminology suggestions

Save term rules in the project's `caption_glossary`. Each rule lists its
preferred `replacement` spelling and its `variants`. For example:

```json
"caption_glossary": [
  {"replacement":"BIP SHRINCS","variants":["bib shrink","bib shrinks","lip shrink","lip shrinks",
    "kip shrink","kip shrinks","nip shrink","nip shrinks"]},
  {"replacement":"SHRINCS","variants":["shrink","shrinks"]},
  {"replacement":"ECDSA","variants":["ECBSA"]},
  {"replacement":"SHA-256","variants":["shard 56"]},
  {"replacement":"Blockstream Research","variants":["Bloxham Research"]},
  {"replacement":"SLH-DSA","variants":["SLH DSA","SLHDSA"]}
]
```

FreeJ allows up to 32 rules with 1 to 32 variants each. Use 1 to 8
ASCII letter or digit words per phrase, with an 80-byte limit. Words in
glossary entries can be separated by spaces or a single ASCII hyphen.
Caption matching ignores ASCII case and accepts spaces, tabs or a single
ASCII hyphen between words. Phrases stay on one line. The longest match at
each starting word wins. A preferred spelling participates in the matching,
so `SLH-DSA` stays as written and `slh dsa` becomes `SLH-DSA`. FreeJ rejects
normalized phrases that specify conflicting replacements. Underscores and
non-ASCII characters count as part of a word, so embedded matches such as
`shrink` in `Éshrink` are left intact.

```sh
freej edit suggest-captions keynote-review/glossary-layouts.json --attachment keynote-captions --json
```

The command is a dry run. The report includes the saved `expected_revision`,
the original `cue`, and the `before` and `after` text for each suggestion.
It evaluates the current caption text and preserves its hidden state. Copy
only the accepted `operation` objects to the `operations` array of a
`freej-edit-patch` version 1 file. Use the report's `expected_revision`.
For example, select the correction for `srt-1` and leave out `srt-10` to
preserve “Shrink the diagram.” Then apply the selection with
`freej edit patch keynote-review/glossary-layouts.json --patch accepted.json --json`.
Run `suggest-captions` again to review the remaining cues.

## Installed effects and timeline controls

`freej edit capabilities --json` inspects the actual installed native providers
without opening a display or audio device. `effects` includes stable `id`,
`provider_id`, `plugin_id`, display name, author, type, color model, plugin
version and build SHA-256. Directory modules use `directory:MODULE_SHA256` IDs;
their `plugin_id` is the module digest, and `registration` reports its current
path. Builtins use `builtin:DESCRIPTOR_ID`; their build digest identifies the
static executable containing the bundle. Moving an unchanged directory module
does not change its ID. Display names can repeat and never select a plugin.
Only the existing Plugger registration locations are searched; static builds
expose their closed builtin registry and do not load directory modules.

Parameter IDs (`p1`, `p2`, ...) use one-based ABI order within the pinned plugin.
Descriptors report type, normalized domain/components, default, support and
interpolation modes. Catalog defaults are queried from a fresh 8×8 instance;
project validation reports defaults from the actual canvas geometry. Boolean
values are JSON booleans. Numbers are normalized 0..1; colors are `[r,g,b]`
and positions `[x,y]`, with every component in 0..1. String parameters are
listed with `supported:false`, `default:null` and an explicit native adapter
limitation. Assigning them fails before output. Source/mixer plugins cannot be
used as one-input timeline filters; only filters with successful construction
are renderable. Effect canvases must be multiples of 8 within 8..2048 per edge.

Version-2 sequences may add `transitions` and `composites`. A transition names
two distinct, globally unique clip occurrence IDs at an adjacent same-track cut,
an installed mixer ID, and an explicit numeric progress control. For example:

```json
"transitions":[{"id":"join","outgoing":"shot-a","incoming":"shot-b",
 "inputs":["shot-a","shot-b"],"plugin":"builtin:sleid0r_wipe-left",
 "parameters":{},"progress":{"parameter":"p1","from":0,"to":1},
 "overlap":{"num":1,"den":2},"easing":"linear"}]
```

The positive overlap is centered on the cut. Half comes from the outgoing
post-trim source handle, half from the incoming pre-trim handle; both must
contain continuous displayed pictures. The overlap also fits within each
selected duration. Another clip intersecting that join is ambiguous unless it
is the explicitly named third mixer input. Clips retain their saved placement,
duration and source clock. This operation does not move, fade or link audio.

At rational output cadence F the active interval is `[cut-overlap/2,
cut+overlap/2)`. First and last sampled frames are `ceil(begin*F)` and
`ceil(end*F)-1`. Progress maps those frames exactly to `from` and `to`; the
mapping can be reversed. `ease-in-out` applies smoothstep between them. An
overlap containing only one project frame cuts to the incoming occurrence at
that frame without invoking the mixer; an interval with no frame is rejected.
Endpoint pixels follow the named plugin and ordered inputs: the host does not
guess endpoint direction. Reversing `inputs` reverses which pictures the plugin
receives. A progress parameter cannot also appear in `parameters`.

`composites` supports arbitrary blend mixers without a progress control:
`{"id":"blend","inputs":["a","b"],"plugin":"builtin:addition",
"parameters":{},"at":{"num":0,"den":1},"duration":{"num":1,"den":1}}`.
Each input must cover that complete interval. Mixer2 takes exactly two named
video occurrences and Mixer3 exactly three; an implicit matte is never supplied.
All inputs share one video track. Simultaneous placements cannot consume the
same occurrence. Output replaces those occurrences at the highest input's
document position. Each input is transformed into the selected layout with
straight alpha on a transparent canvas before mixing; the output is composited
over lower picture layers. Artwork remains below it and titles remain above it.
Clip opacity uses project time; existing edge fades hold their endpoint over
trimmed handles. Native instances are local to the composition source and reset
and replay at project cadence when seeking. Plugin evaluation limitations still
apply; canvas construction is checked for every saved layout.
`validate` reports resolved mixer intervals, inputs, endpoints and descriptors;
`explain --frame N` reports active placements and the mapped progress value.

Version-2 projects may add an ordered `effects` array. The list runs after the
video tracks and titles, with format conversion for the plugin's channel order.
For example, after selecting a real installed brightness ID:

```json
"effects":[{"id":"grade","plugin":"builtin:brightness","bypass":false,
 "parameters":{"p1":{"value":0.5,"interpolation":"linear","keys":[
   {"at":{"num":0,"den":1},"value":0.5},
   {"at":{"num":1,"den":1},"value":0.75}]}}}]
```

Every control has `value`, `interpolation` and `keys`, following
`editor/editor-control.schema.json`. Key times are absolute project times in
strictly increasing order, within the project duration. `value` holds before
the first key; values hold after the last key. `linear` and `ease-in-out` interpolate between
explicit numeric keys; boolean, color and position controls use `hold` and
switch exactly at each key. Missing parameters retain the plugin's actual
defaults. `bypass:true` skips processing while preserving the ordered entry;
the dependency and its supplied parameters must still validate. Unknown IDs,
invalid types/domains, unsupported interpolation and failed construction are
reported before an output is opened. `explain --frame N` reports the exact
presentation time, bypass state, descriptor and values read back from fresh
native parameter setters, including plugin quantization.

For saved sequences, `clips[].effects` and video `tracks[].effects` contain the
same ordered filter entries. `master_effects.before_titles` and
`master_effects.after_titles` provide two master chains. Every entry has its own
globally unique occurrence `id`, even when several entries use the same plugin.
Each placement owns separate native state. `bypass` preserves its saved place
and controls while skipping dispatch. Each chain permits up to 64 filters;
the total is limited to 1024 filters per project. Audio tracks and clips reject
these picture chains.

Picture evaluation order is crop/pixel aspect/rotation and layout fit/position,
then clip filters on a transparent canvas at the selected layout size, then the
clip opacity/fade envelope, then a join or composite mixer. Clips composite in
saved order within their track; track filters process that completed transparent
track before it composites over lower tracks. Layout artwork remains below the
tracks and geometry cues above them. The master before-title chain processes
that picture; titles/captions follow; then the master after-title chain, the
existing top-level `effects` array in its original order, and `picture_fade_out`.
This keeps a clip grade from changing the incoming clip or overlaid text.
Filters can change alpha; the compositor uses their straight-alpha output.

Clip filter entries accept `clock:"local"` (the default) or `clock:"project"`.
Local key times and plugin time start at zero at that occurrence's saved `at`,
independent of its source trim. Pre-trim transition handles hold local time at
zero; post-trim handles hold the final automation value. Local keys fit within
the selected clip duration. Project keys and all track/master/legacy filters
use absolute project time, bounded by the project duration. Clip chains run on
every needed input picture, including handles and pictures whose opacity is
zero. Seeking reconstructs the separate placement instances and replays the
same project ticks; plugin-specific repeatability limits still apply.

`explain` reports scoped entries, placement targets, selected clocks and
evaluated parameters under `scoped_effects`. Swatch `before.bmp` removes all
filter chains and the final picture fade while retaining transforms, mixers
and titles; `after.bmp` uses the full saved placement order.

`edit schema sequence` and `edit schema patch` expose the saved picture and
typed edit shapes. Use `add_transition`, `update_transition` and
`remove_transition` (or the corresponding `_composite` operations) with
`id`/`value` and optional add-before ordering. `add_clip`, `update_clip` and
`remove_clip` operate on existing assets and preserve the targeted occurrence
ID. The existing append operation can also introduce a new asset.

`set_effect_chain` takes `id`, `placement` and `value`: the placement is `clip`
or `track` with that target's stable ID, or `before_titles`/`after_titles` with
`id:"master"`. Value is the complete ordered filter array; null removes the
chain. Generated inverses preserve absent collections and master containers.
Reorder entries in that array while retaining their occurrence IDs. Each
operation validates the complete intermediate project. Remove a join before
moving, trimming or deleting its inputs, then add its revised binding in the
same atomic patch. A dangling reference, broken cut, missing handle or invalid
clock rejects the patch and preserves the previous project. A split that would
duplicate scoped filter IDs is rejected; remove the chain first, split, then
assign separate chains with fresh occurrence IDs. Undo refuses to discard
intervening scoped filter edits on either split half.

Review identities and delivery recipes include the project/input ordering and
every mixer/filter occurrence's provider, stable plugin ID and loaded build.
Changing only a scoped control or mixer input order invalidates the previous
review/delivery identity. Directory modules are protected against output
replacement and checked again before publication; active directory operations
retain the existing restriction on review approval. `capabilities` reports
picture placement, input, geometry, bounded replay and repeatability limits
before export. Render/verify use the same selected-layout evaluator and saved
dependency identity. Invalid projects fail before replacing an output.
Loaded directory modules are executable code and must remain immutable during
evaluation. Atomic pathname replacement is detected before publication;
rewriting an already mapped shared object in place is outside the input
snapshot guarantee and can terminate its host process. The static BUNDLE
provider has no mutable external module dependency.

Video clips may also add `transform.controls` with numeric controls named
`opacity`, `x`, `y` and `scale`, using the same keyframe objects. Defaults are
1, 0, 0 and 1. Opacity is constrained to 0..1, position offsets to ±32768 canvas
pixels and scale to 1/16..16. Scale multiplies the existing fit/fill sizing
around the canvas center; x/y then translate it. Opacity multiplies the fade
envelope and is quantized to a rational grid of 1/1,000,000,000 before the
existing exact rounded blend. `explain` reports evaluated controls and effective
rational alpha. Clip controls affect the video contribution; title geometry
retains its own explicit transforms and clipping diagnostics.

```sh
freej edit swatch project.json --frame 37 -o swatch-37 --json
```

This publishes a new immutable directory containing `before.bmp`, `after.bmp`
and `swatch.json`, with a maximum image edge of 256 pixels. Both pictures use
the normal project evaluator at the selected exact frame, replaying earlier
ticks for stateful effects. Before preserves clip controls/titles and removes
the effect list; after retains it. The JSON includes the chosen frame/time and
its explanation. Existing destinations and source assets are preserved. Normal
renders and cut previews use the same presentation-time effect path; live
scheduling and its native ABI keep their existing entry points.

## Offline audio mix and named taps

Version-2 audio tracks accept an optional `mix` object. Omitted settings preserve
unity gain, audible output, zero delay and additive mixing. `gain` is 0..16,
`mute` is boolean, and `delay` is a nonnegative rational in project seconds.
Delay shifts the clip and its fades and extends the project end as needed.
Clip `at` still places the selected source trim; original decoded timestamps,
codec priming/discard and timestamped gaps remain authoritative. There is no
resampler lookahead latency to compensate. Linear interpolation uses the next
contiguous decoded sample; at EOF or before a gap it holds the last sample
interval. Gaps and inactive clip intervals are silence. This simple converter
does not provide an anti-alias filter for downsampling.

For the keynote, set the speech track's `mix` to
`{"gain_db":11,"limiter":true}`. Set the speech clip's `at` to
`{"num":5,"den":1}`, `fade_in` to `{"num":2,"den":25}` and `fade_out` to
`{"num":1,"den":2}`. Use one gain unit per track. `gain_db` accepts
−120 through +24 dB and multiplies each clip by `10^(gain_db/20)` before
limiting. The optional FFmpeg limiter takes interleaved double PCM, links all
channels and caps the absolute sample peak at 0.79 of full scale. Attack is
5 ms and release is 50 ms, with auto-release and makeup gain off. FreeJ
compensates the 239-sample look-ahead at 48 kHz and drains the tail.
Clip fades follow the limiter, then FreeJ sums the clips, applies track
controls and sums the master. At 48 kHz the two fades span 3,840 and 24,000
samples. The final included sample has fade weight 1/24,000. The exclusive
end has weight zero. Layout changes keep the same mix.

Set the sequence's `picture_fade_out` to `{"num":1,"den":2}` to fade
the entire finished picture to black over the same final half-second.
FreeJ scales the RGB values after artwork, clips, titles, captions and effects.
The last 25 fps frame begins 40 ms before the exclusive end and retains 8%
brightness. `edit explain` reports its rational `picture_gain`.

On a seek, FreeJ looks back for a below-ceiling span long enough to finish
the attack and release. It replays from there, or from the clip trim when
speech remains above threshold. Retained PCM stays bounded in either case.

Output channels are 1..8. Equal counts map by index; mono duplicates to every
output channel. Conversion to mono averages all input channels. Other layouts
map matching indices, discard excess inputs and zero missing outputs. These
are explicit numeric channel rules, with no speaker-layout inference.

For example, mix a separate music asset with an explicitly selected embedded
dialogue clip on another audio track:

```json
{"id":"music","kind":"audio","mix":{"gain":0.4,"mute":false,
 "duck":{"tap":"pre:dialogue","threshold":0.05,"reduction":0.2,
         "attack":{"num":1,"den":100},"release":{"num":1,"den":20}}}}
```

`source:CLIP_ID` is trimmed, placed, delayed, channel-mapped and rate-converted
PCM before fades. `pre:TRACK_ID` sums that track's clips after clip fades,
before gain, mute and ducking. `post:TRACK_ID` includes gain, mute and ducking.
`master` sums routed post-fader tracks and multiplies optional
`audio.master_gain` (0..16, default 1). Float headroom is retained above ±1;
there is no hidden limiter or loudness normalization. Muting leaves source/pre
taps active. An external file is mixed by adding an audio clip. Adding
`mix.replace: "dialogue"` on its track removes that target track from the
master route for the whole project; source/pre/post taps of the replaced track
remain available to analysis and sidechains, including outside replacement
clip intervals. This changes routing without modifying either asset.

Ducking measures the maximum absolute channel sample of its named sidechain
tap on each output sample. Above `threshold` (strictly greater), target gain is
`reduction` (0..1); otherwise it is 1. Starting from 1 at project sample zero,
gain follows `g += (target-g) * min(1, 1/(seconds*sample_rate))`, using attack
when target is lower than g and release otherwise. Zero time switches
immediately. The smoothed gain multiplies track gain before mute. Evaluation
always starts from the project origin, so a seek has the same history as an
export. Unknown tap/replacement references and all post/master/replacement
dependency feedback cycles are rejected during validation.

```sh
freej edit audio-tap project.json --tap pre:music --frame 37 --json
```

This inspects one global tick with per-channel RMS/peak and canonical float32
PCM digest. `validate` lists all taps and the conversion/headroom rules;
`explain` reports placement, delay and track settings. Render, preview and tap
inspection use the same in-process evaluator, without PipeWire or an audio
device. Offline tap inspection and analysis retain their 256 MiB full-project
tap budget. Sequence rendering and playback pull aligned 4,096-sample-frame
blocks. Each active tap uses at most `4096 × output channels × 4` bytes in
that block, subject to the same combined 256 MiB ceiling. Each source read
covers the block's time span at its own rate, with one extra source sample
on either side for interpolation. The source reader caches the decoder frames
intersecting that span and retains just the frames needed at the next block
boundary. The player requests at most a quarter-second of output per
queue fill. Sidechains carry one double-precision envelope per active ducked
track and reconstruct earlier blocks after a backward seek.

The loader still hashes complete media, indexes presented pictures and
validates audio timestamps, priming, handles and finite PCM. Validation
discards each conversion block immediately. Consecutive audio and picture
requests reuse their decoders. Leaving a video clip releases its decoder
and cached picture. On a seek, independently decodable PCM and
FLAC blocks can restart at a validated timestamp. Stateful audio codecs
decode the intervening prefix when needed to reconstruct history. Time
trims retain the source clock and frame trims retain the presentation index.

## File analysis and reproducible audio controls

```sh
freej edit analyze project.json --tap pre:music --settings analysis.json --cache ./analysis-cache --json
```

Analysis reads the selected version-2 project's file PCM directly, with the same
named taps and sample grid as export. Omit `--cache` for an uncached calculation;
omit `--settings` for defaults. No audio device or external executable is used.
The installed `editor-analysis.schema.json` describes optional settings:
`window` is a power of two in 64..8192 (default 1024), `hop` is 1..window
(default window/4), and `channel_mix` is `mean`, `left` or `right`. Mean averages
the mapped output channels; selecting absent right audio is an error. Optional
`bands` replaces the defaults with at most 32 uniquely named objects containing
`name`, `low_hz` and `high_hz`, with increasing bounds within Nyquist.

Every point gives its integer sample position and rational project time, RMS,
peak, FFT magnitude, named band values and onset strength. Windows are centered
at sample 0, hop, 2×hop, through the first center at or beyond EOF, with silence
padding outside the project. RMS/peak use the unwindowed samples. FFT uses a
periodic Hann window and the existing FFTW backend's complex magnitude,
normalized by the Hann sum; interior single-sided bins are doubled. Bin k is
k×sample_rate/window Hz. A band's value is the square root of the sum of squared
magnitudes of bins in its half-open Hz interval. Default bands are bass
20..250 Hz, mid 250..2000 Hz, and high 2000 Hz..Nyquist. These values describe
amplitude energy; they are not calibrated loudness measurements.

The onset envelope is the positive increase in maximum absolute PCM over each
trailing hop. Events exceeding `onset_threshold` (default .02) and separated by
at least .1 seconds report the trailing hop's end and confidence
strength/(strength+threshold). Timestamp delay is at most one hop; centered
spectral features can include audio up to half a window in the future. Final
padding retains attacks in the last partial hop. Beat inference uses median
intervals between these onset-envelope events. It reports 60..180 BPM only with
at least four onsets, at least 80% of intervals within 15% of the median, and
confidence at least .5. Confidence is the minimum of interval regularity and
onset confidences. Silence (peak below 1e-5), insufficient attacks, irregular
intervals and unsupported tempo produce `bpm:null`, no beat events and an
explicit abstention reason. This conservative estimator does not infer missing
beats or alternate metrical levels.

Cache keys include actual asset content digests, the project/tap dependency
graph, canonical settings, the evaluated PCM digest, the algorithm/mix version,
FFTW backend version and decoder version. Decoding still happens on a cache hit
to establish PCM identity. Each complete cached result has a checksum; invalid
or partial entries are recomputed. Cache publication never replaces existing
paths, sources, fonts or the project. Existing invalid entries remain intact.
Moving unchanged assets preserves content identity, although changed project
paths/settings conservatively invalidate the cache. Results expose the key,
hit status and path. Analysis is bounded to 32768 points and two million
spectral values; increase hop or shorten the project when that limit is reached.

To index a song, pass a settings file containing `{"detector":"btrack-v1"}`
to `edit analyze`. This mode reads the selected tap in bounded blocks, averages
its output channels, and runs the same BTrack processor as live PCM. Each
`beat.events` entry contains a zero-based `sample` on the **project sample
clock**, its exact rational `time` in seconds, and the local tempo in beats per
minute (`bpm`). Even a `source:CLIP` tap includes the trim, placement and track
delay. Choose `pre:music` to follow the music before track mute or master gain.
Acquisition and unsupported predictions in silence produce no events. The
report stores one entry per confirmed beat and omits per-hop spectra. The
limit is 30 minutes of sequence time and 8192 events.

The optional beat cache stores ordered sample/BPM pairs. Its filename identifies
the routed sources, streams, trims, timing, mix policy, project audio format
and detector/decoder versions. The reported cache key also fingerprints the
actual mono PCM in sequence order. A hit checks those samples and the stored
index checksum and skips BTrack processing. Changes to picture settings or an
unrelated audio track can reuse an index when the project duration is unchanged.

Version-2 projects may add an `audio_reactions` list and optional project-relative
`analysis_cache` directory. Each mapping follows `editor-react.schema.json`:

```json
"audio_reactions":[{"id":"bass-pulse",
 "target":{"kind":"title","id":"caption","parameter":"scale"},
 "tap":"pre:music","feature":"band:bass","analysis":{"window":1024,"hop":256},
 "gain":0.1,"bias":1.0,"min":1.0,"max":1.04,
 "attack":{"num":1,"den":100},"release":{"num":1,"den":10}}]
```

For a recorded beat mapping, set `analysis` to `{"detector":"btrack-v1"}`
and choose one of the following features. All return zero before acquisition
and on a tap with no confirmed beats.

| Feature | Value at the requested sequence time |
| --- | --- |
| `beat_pulse` | 1 from each confirmed beat up to, excluding, its end; otherwise 0. Optional `pulse_duration` is rational seconds, 1/1000 through 1, default 1/10, rounded to the nearest project sample. A new beat retriggers the pulse, including at the final beat. |
| `beat_phase` | Ramps from 0 toward 1 between adjacent confirmed beats, wrapping to 0 at the next beat. Returns 0 after the last beat and across gaps longer than 1.5 local periods. |
| `beat_bpm` | The current beat's tempo in beats per minute. Holds until the next adjacent beat. At a long gap or final beat it expires after one local period (60/BPM, rounded to project samples). |

The mapping applies `clamp(bias + gain × feature, min, max)`. Zero attack and
release follow that target immediately. Positive attack and release are
continuous first-order time constants in seconds for rising and falling
values. The envelope starts at clamped bias. FreeJ integrates the clamped steps
and ramps from the recorded beat times, so a seek recovers the same value as
playing through. Frame export samples the exact requested time. A pulse wholly
between two video frame starts can appear in a fractional-time export while
both video frames sample its resting value. Beat mappings share preparation of
the same tap and have no per-output-frame curve in the validation report.
`edit explain` gives the raw feature and mapped value for the requested frame.

Legacy features are `rms`, `peak`, `onset_strength` and `band:NAME`. Mapping
first computes clamp(bias + gain×feature, min, max). Starting at clamped bias,
the envelope advances once per output sample in chronological order, holding
the latest feature point: `g += (target-g) * min(1,1/(seconds*sample_rate))`.
Attack applies to increases, release to decreases; zero time switches
immediately. Each frame samples the envelope after processing its first sample.
All curves are computed from project sample zero, so seeking and fresh exports
have identical history. A project accepts at most 64 mappings. Legacy frame curves support up to 65536 frames.

Permitted targets are video clip `opacity`, `x`, `y`, `scale`; title `scale`;
and installed numeric effect parameter IDs. Bounds must stay inside the target
domain. Title scale is a 1/16..16 multiplier on the pinned, already transformed
title raster, anchored at its declared x/y and sampled at nearest pixel centers.
The example constrains it to 1.00..1.04. Audio gain/tap targets, text/string
mutation, duplicate targets and targets with explicit keyframes are rejected.
Audio dependencies therefore cannot acquire a visual-to-audio feedback path.
For legacy feature mappings, `validate` exposes complete frame curves; `explain --frame N` identifies the
tap, feature, analysis key, mapping, raw value and smoothed value responsible
for each control. Render, cut preview, swatch and effect readback use those
same frame controls. Live scheduling and AudioCollector's legacy real-spectrum
output retain their existing behavior.

## Source boundary evidence

`freej edit index-boundaries PROJECT --clip ID --json` measures the selected
source stream without changing the project or media. Version 1 limits each
index to 120 seconds and 2000 pictures. Version 1 projects index the selected
video and optional embedded audio; version 2 indexes the clip's selected video
or audio stream independently. This keeps music and dialogue evidence separate.
Video includes source handles. Audio-only clips index their selected source
interval. `--map` adds each event's intersection with the selected clip, using
`sequence_at + source_time - source_begin`; audio `sequence_at` includes the
intentional track delay, which is also reported. Outside events have a null mapping.
Partial trims retain their exact rational times. All intervals are half-open;
point events have equal endpoints. A mapped end is a boundary, not a held frame.

Reports retain original PTS/time base, picture intervals, normalized luma,
adjacent changes, settings, decoded color metadata changes, source digest and
uncertainty. Measurement reuses the existing presentation index in one linear
decode pass, verifies each decoded PTS and time base against that index, and
retains small sample grids. The index contains timing records rather than cached
RGB pictures; measurement no longer reopens and seeks the source for every
picture. The report identifies the measurement pass and verified picture count.
A 32×32 center-sampled grid uses SDR RGB code-value luma
(.2126 R + .7152 G + .0722 B), normalized to 0..1. Measurement conversion honors
full/limited source range and the declared BT.709/BT.2020/BT.601 matrix; unspecified
YUV range/matrix falls back to limited/BT.601 and is identified in metadata.
Known PQ/HLG inputs are unavailable. This is a local visual heuristic, not a
semantic scene classifier or HDR grading tool. Rendering keeps its existing
conversion path. Rotation and pixel aspect do not change mean luma.

Stable black border rows/columns across the entire source are excluded before
measurement. `--settings FILE` can instead supply `active_picture` in decoded,
unrotated source pixel coordinates after decoder cropping. A persistent dark
shot above the configured black threshold stays a picture. Hard cuts require
stable evidence on both sides, so a one-picture flash and its return are withheld.
Monotonic luma runs retain fade direction and observed endpoints. A completed
fade requires `persistence` pictures at a stable endpoint level (including the
endpoint picture), with luma within `fade_step` and no large adjacent change.
Runs interrupted by a hard change, direction reversal or source end retain
`completed:false`, a termination reason and uncertainty; `after-fade` ignores
these incomplete runs. Uncertainty summarizes counts by direction and termination;
every event retains its exact interval and diagnostic reason. A persistent black or nonblack hold can establish
completion. Persistent black runs yield a separate dark interval and first
returning picture. Insufficient pictures
and brief darkness remain evidence with no hard-cut recommendation. These
heuristics can miss texture-only dissolves, slow pans and small local cuts.

Audio uses source PCM directly without avfilter, FFT, an audio device or runtime
tools. Each complete nonoverlapping hop reports the maximum channel RMS and
peak, preventing phase cancellation. The adaptive quiet threshold is
`min(quiet_max, max(.0001, twentieth-percentile RMS * quiet_ratio))` (the
percentile is 20%, at sorted index count/5). Quiet needs at least `persistence`
hops; transient RMS rises remain independently labeled events. The final partial
hop is disclosed. Discontinuous sample clocks withhold acoustic recommendations.
A quiet span is an acoustic gap, never evidence of a word ending; overlapping
music may mask speech gaps. No speech recognition or transcription is assumed.
The installed `editor-boundaries.schema.json` describes defaults and domains.

`--words FILE` accepts the installed `editor-words.schema.json`: format
`freej-word-cues`, version 1, the exact `source_digest`, selected audio `stream`
and `cues` containing unique `id`, `text`, rational `begin` and `end`. Cues use
source presentation time and must lie in the indexed interval. They appear as
`protected_word` evidence with user-imported provenance. No file is written.

## Compare cut alternatives

`freej edit suggest-cuts PROJECT --clip ID --request REQUEST --words WORDS --json`
returns proposed **end trims** of a stable version-2 clip. The existing clip's
placement and source start stay fixed; other clips stay in place, so extending
or shortening the clip can create an overlap or gap. This is not a ripple edit.
Video and audio end trims are supported. Version-1 extraction remains available;
its documents do not support the version-2 revision-checked proposal protocol.
Omit `--words` when no user-imported word alignment is available.

The installed `editor-suggestions.schema.json` describes requests, for example:

```json
{"at":{"num":1,"den":1},"tolerance":{"num":7,"den":20},
 "intent":"preserve-dialogue","dialogue_clip":"voice",
 "music_tap":"pre:music","protect_words":true,"limit":5}
```

`at` and the inclusive search window use exact sequence time. Tolerance cannot
exceed ten seconds; results never widen it. Candidate times comprise the request,
the original cut, source-picture boundaries and measured signal endpoints.
There is no snapping: a partial-picture trim remains exact, including on VFR
sources. Every result reports requested/resolved/source times, the signed
`delta = resolved - requested`, the change from the original end, the source
picture held immediately before the cut and remaining source handles. Zero
tolerance with `nearest` preserves a fixed exact trim. Empty results use
`no_match:true` and rejection counts; they do not weaken the requested intent.

`dialogue_clip` selects independent source PCM for acoustic gaps/transients and
the source identity for `--words`. `music_tap` selects an explicit L5 tap, such
as pre-fader music while the audible dialogue mix remains different. Analysis
defaults to a 256-sample window, 64-sample hop and left channel; `music_analysis`
uses the L5 settings schema. L5 beat confidence/abstention, onset alignment and
the exact hop are retained. An abstained beat estimate can still support an
explicitly labeled local music onset; it never becomes a claimed inferred beat.
Without word cues, dialogue reasons remain acoustic-gap evidence.

`protect_words` defaults to true. A cut strictly inside an imported word is
excluded; its beginning/end remain legal word boundaries. `protection_locked`
requires imported cues and enforces protection even if `protect_words` is false.
`locked_boundaries` make any swept boundary change touching those times illegal.
`locked_intervals` protect the half-open swept region between the current and
proposed end, including proposals inside the interval. An unchanged original
cut is allowed by these edit locks. Optional `handles.before` requires at least
that retained source duration; `handles.after` requires unused source after the
proposed cut. Source extent, existing fades and complete proposed-project
validation also constrain legal proposals.

Ranking exposes each signal, its source identity, timestamps and measurements.
`preserve-dialogue` scores `4*quiet + 2*word_end - 2*dialogue_transient`;
`on-beat` scores `4*music_beat + 2*music_onset`; `after-fade` scores
`4*after_fade`, at or just after a completed fade-out. `nearest` uses score 1.
Quiet spans match throughout the measured gap, including its endpoint. Other
signals decay linearly within one output frame (music uses its analysis hop).
Scores are rounded to millionths, then ties use exact absolute requested delta,
then earlier time. A nonpositive intent score is a no-match candidate. Search
is bounded to 4096 candidate times, 20 returned alternatives and 64 proposed
project validations; an exhausted bound returns an explicit capability error.
The underlying source detector and L5 analysis limits still apply.

Suggestions do not apply edits or write project/source files. Each changed
candidate contains a revision-checked `patch`, an `inverse` and L3 `preview.argv`
plus a contact-sheet path. Save the selected patch to its advertised filename,
then run those arguments to audition it. For example:

```sh
freej edit preview project.json --around-end out --proposal chosen.patch.json -o alternative --json
freej edit patch project.json --patch chosen.patch.json --dry-run --json
freej edit patch project.json --patch chosen.patch.json --json
```

`preview --proposal` validates the patch with the existing dry-run transaction,
evaluates the proposed document in memory and renders paired stills, sound and
contact sheet through L3's normal renderer. It leaves the saved project intact;
the usual project lock file may be created. A stale revision fails before
preview publication. Original `preview --around` behavior remains available;
`--around-end` also permits EOS, showing only the final picture when no following
picture exists. An unchanged candidate has no patch/inverse and auditions the
original directly. Only the explicit `edit patch` command applies the choice.

## Named title styles and safe-area anchors

Version-2 sequences may include a `design` object. Declare colors as named
`#RRGGBBAA` values and title defaults under `roles`. A cue can name a role,
supply its own text and interval, and override individual style properties.
The resolver overlays `design.formats[canvasShape][role]` and then cue fields
onto the base role. Shape is landscape, portrait or square according to the
encoded canvas dimensions. Nested objects are replaced as units. Reference
colors with `$name` in foreground, background or outline.color. The embedded
sequence and title schemas describe these optional fields.

Anchors place the transformed title box inside its safe rectangle. Choose
top, center or bottom with left, center or right, using `center` for the
middle point. The transform x/y values offset the result. Unanchored titles
keep absolute placement. Numeric clip and effect controls also accept
`ease-in-out` interpolation, with progress given by `t*t*(3-2*t)` between keys.

Run `design_study.py` from the River at dawn example to render, verify and
sample landscape and portrait deliveries from the same roles and audio signal.

## Composing text and images with Clay

A layout is a single RGBA image layer. Use `ImageLayer.layout(scene)` in a
show, or `freej edit layout scene.json -o new.png --json` to produce the same
image without a screen. Both return bounding boxes keyed by node ID. Rendering
happens when the script updates the scene. The layer can then be moved, blended
or filtered independently. The native adapter uses the pinned
[Clay v0.14 header](https://github.com/nicbarker/clay/tree/b25a31c1a152915cd7dd6796e6592273e5a10aac)
for layout, SDL_ttf for glyph measurement and rasterization, and SDL_image for
source images. The zlib license is distributed with FreeJ.

Use `freej edit schema layout --json` for the node contract. Text and image
paths in a saved scene resolve beside the JSON. In a live script they resolve
against the working directory. For complete portrait and landscape scripts,
see `doc/editor-demo/layouts` in a checkout, `share/doc/freej/editor/layouts`
in a normal installation, or `examples/layouts` in a static release.

To arrange existing live layers, call `measure_layout(scene)` and pass a named
box from its `boxes` result to any attached visual layer's `place(box, fit)`.
The SDL and software viewports fit the current filtered frame on each draw.
The default is `contain`. Select `cover` for a center crop or `stretch` for an
exact fill. A zero-size box hides the picture. The viewport's usual layer
order determines overlap. `place(null)` releases the slot. Apply new boxes
after a viewport resize. See `live-layout.js` in the layout examples.
