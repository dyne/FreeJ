# FreeJ saved-edit commands

Use the chosen FreeJ binary directly for one-off edits, exports, and delivery.
In an extracted release, use its `bin/freej` if FreeJ is absent from PATH.
Run `freej edit --help` for the installed command syntax and
`freej edit capabilities` for its available presets, codecs, and effects.
In the examples below, `freej` means that executable.

## Render a video

Start with the user's saved YAML or JSON project. If the user supplies media
instead, [create a saved edit](../SKILL.md#start-from-the-media) with the native
CLI and add the requested cuts, layers, and timing there. Confirm the intended
layout and delivery format. Use a fresh output filename unless the user has
authorized replacing it. Run from the project directory when using relative
command arguments.

```sh
freej edit capabilities
freej edit validate rough.yaml --preset reference
freej edit render rough.yaml --preset reference -o delivery.mkv
freej edit verify rough.yaml delivery.mkv --target technical
```

- `reference` is the default preset. It writes lossless FFV1 video and, when
  present, float32 PCM audio in Matroska (`.mkv`).
- Choose `webm-sdr` and a `.webm` filename for web delivery if the build
  advertises it. Validate against that preset first. It writes VP9 video and,
  when present, Opus audio. Select `--target web` for the web loudness and
  peak checks or `--target technical` for technical checks alone. See the
  [WebM requirements](../guide/editor.md#shareable-sdr-delivery).
- To render a named layout, pass the same `--layout NAME` to `play`,
  `preview`, `render`, and `verify` when you use them. Omit it consistently
  to use the project's default layout.
- Use `preview`, `swatch`, or `frame` for an audition or still. For a video
  deliverable, finish with `render` and verify the actual output under the
  same project and layout. Inspect the render and verify exit statuses and
  reports before claiming delivery. A failed verification can include an
  `issues` list.

Report the output path, preset, layout if selected, and verification result.
For long renders or delivery checks, see the [verification guide](../guide/editor.md#verify-the-delivered-file).

## Animate a path in YAML

The [path reveal example](../examples/path-reveal.yaml) is a complete native
version-2 sequence with no external assets. From the repository root, use
the FreeJ executable built from this checkout:

```sh
freej edit validate .agents/skills/freej/examples/path-reveal.yaml --preset reference
freej edit play .agents/skills/freej/examples/path-reveal.yaml
freej edit render .agents/skills/freej/examples/path-reveal.yaml --preset reference -o path-reveal.mkv
freej edit verify .agents/skills/freej/examples/path-reveal.yaml path-reveal.mkv --target technical
```

In an installed skill, use its `examples/path-reveal.yaml` path. Edit the
`geometry_cues` list to reorder cues. Each inline path reveal requires
`version: 1` on its binding. The enclosing sequence uses `version: 2`.
Edit `reveal.path.commands` to change the
named drawing. It accepts the same `M`, `L`, `C`, and `Z` commands as an existing
geometry cue. The cue's `at` sets its sequence start, and the cue's `duration`
sets the reveal time in rational seconds. In the example, change that duration's
`num` from 2 to 4 to slow the reveal. The top-level `duration` controls the end
of playback.

The marker is visible at the path's start on the first cue tick. The stroke
reveals linearly by distance over the cue's interval, and the complete drawing
then holds until the sequence ends. At 2 s in the original example the
marker is at (120, 112). With a four-second reveal it is at (80, 76).
Use `freej edit explain PROJECT --frame 48` at 24 fps to check the cue's
progress and endpoint. Use `freej edit frame PROJECT --time 2/1 --alpha straight -o midpoint.png`
to export the same instant. Cadence changes the output sampling and frame count
while the YAML drawing stays the same.

Each reveal has one path, a one-pixel stroke, and one circular marker. Use
decimal integers encoding `0xRRGGBBAA` for the stroke and marker colors. The
cue canvas is contained and centered in the selected layout and composites
in `geometry_cues` order, above the picture and below titles and effects.
Cubics use FreeJ's flattened path measurement. A move between contours jumps
the marker without consuming distance. Eased progress, a marker offset or shape
other than a circle, and a separate cue end after the reveal are outside this
form. The frame-based cue bindings below remain available.

## Compose cues exported by JavaScript

A version-2 YAML edit can also composite several precomputed cues from separate
JavaScript shows. Each authoring show runs once in the trusted local FreeJ host and
exports a supported geometry or vector cue. Playback and rendering read
those cue files as data. Use `freej -j show.js` with
`include(path)` to combine reusable script modules within one live show.
Full live shows using cameras, SVG animation, or other operations outside
the cue formats can be [recorded as media](scripting.md#record-a-live-performance)
on a recording-capable build and added as clips.

Run each authoring show with its own fresh cue filename and keep its exported
SHA-256. In the project, add one `geometry_cues` entry per export. For two
24 fps cue files, this template places both over the first second of the
sequence. Replace the digest placeholders with the exported hashes.

```yaml
geometry_cues:
  -
    id: background-ink
    path: background-v1.json
    sha256: "HASH_FROM_FIRST_SHOW"
    at:
      num: 0
      den: 1
    range:
      start: 0
      end: 24
    layers:
      - 0
    fit: fit
  -
    id: foreground-ink
    path: foreground-v1.json
    sha256: "HASH_FROM_SECOND_SHOW"
    at:
      num: 0
      den: 1
    range:
      start: 0
      end: 24
    layers:
      - 0
    fit: fit
```

Paths are project-relative and IDs are unique. `at` is sequence time in
rational seconds, `range` is a half-open range of cue frames, and `layers`
selects saved drawing layers by zero-based index. Later entries composite
over earlier ones. Give cues different `at` values to sequence them.
Keep each cue inside the edit's duration. A sequence accepts up to 16
bindings with 16 MiB of resolved cue data across both forms.

Run `freej edit validate PROJECT` and `freej edit explain PROJECT --frame N`
to check placement and active cue frames. Then use the same render and verify
workflow as for other saved edits. See the [cue contract](../guide/editor.md#put-a-geometry-cue-over-footage)
and [runnable vector export](drawing.md#redraw-and-save-with-vectorlayer).

## Command reference

Each invocation starts with `freej edit`. Brackets mark optional arguments.
CLI reports default to YAML. Add `--json` for machine-readable reports.
Interactive commands require a usable screen. Time ranges use rational
seconds, while frame ranges use a start index and an exclusive end index.

| Command | Invocation after `freej edit` | Use and result |
| --- | --- | --- |
| `create` | `create NEW_PROJECT [--video FILE [--video-stream I]] [--audio FILE [--audio-stream I]] --duration N/D [--start N/D] [--fps N/D] [--size WIDTH HEIGHT]` | Creates a version-2 project from local streams. Supply video, audio, or both. `--frames START:END` selects a video frame interval instead of duration and start. An extensionless project name gains `.yaml`. |
| `append` | `append PROJECT --track ID --input FILE --expected-revision N --duration N/D [--start N/D] [--stream I] [--id ID] [--at end\|N/D] [--dry-run]` | Adds a clip at the track end or an explicit sequence time. Also accepts `--frames START:END` for video. Returns the patch and inverse. Dry-run leaves the project file untouched. |
| `patch` | `patch PROJECT --patch PATCH [--dry-run]` | Tests or applies a revision-bound YAML/JSON patch. Keep the returned inverse for undo. |
| `validate` | `validate PROJECT [--preset reference\|webm-sdr]` | Resolves the edit and checks its sources, timing, layout, and optional delivery limits. YAML is brief. JSON includes the resolved report. |
| `probe` | `probe FILE [--video-stream I --frames START:END]` | Reports available streams and source properties. Request a frame range to inspect decoded video timing. |
| `explain` | `explain PROJECT --frame N [--layout NAME]` | Explains what contributes to a sequence frame, including active clips, cues, effects, and audio information. |
| `capabilities` | `capabilities` | Inspects the selected build's available effects, controls, stream features, and delivery presets. |
| `schema` | `schema [NAME]` | Lists embedded schema names or prints one schema, such as `sequence`, `patch`, `geometry-cue`, or `vector-cue`. |
| `play` | `play PROJECT [--layout NAME] [--start HH:MM:SS] [--pause-at HH:MM:SS] [--timings]` | Opens an interactive preview with reload and review controls. `--note ID` returns to a saved note; `--frame N` can refine that view. |
| `preview` | `preview PROJECT -o FILE` or `preview PROJECT --screen` | Produces a file preview or opens the screen player. `--around CLIP_ID -o DIRECTORY [--context-frames N]` and `--around-end CLIP_ID -o DIRECTORY` inspect join edges. Use `--proposal PATCH` with `--around-end` or `--screen` to inspect an unapplied patch. Use `--layout NAME` for a named design. `preview --show SHOW.js --screen` rehearses one trusted live script with native recording and streaming disabled. |
| `swatch` | `swatch PROJECT --frame N -o DIRECTORY [--layout NAME]` | Writes the inspection bundle for a frame. |
| `frame` | `frame PROJECT --frame N --alpha straight -o FILE [--layout NAME]` | Exports one PNG or raw RGBA frame. `--time N/D` selects an exact time instead of a frame. Raw RGBA also accepts `--alpha premultiplied`. |
| `render` | `render PROJECT -o FILE [--layout NAME] [--preset reference\|webm-sdr]` | Encodes the complete saved edit. Use this for delivery. |
| `verify` | `verify PROJECT OUTPUT [--layout NAME] [--target technical\|web]` | Checks the encoded file against the resolved project, including identity, picture timing, and audio where present. |
| `audio-tap` | `audio-tap PROJECT --tap NAME --frame N` | Inspects a named audio tap at a sequence frame. |
| `analyze` | `analyze PROJECT --tap NAME [--settings FILE] [--cache DIRECTORY]` | Produces reproducible audio analysis for the selected tap. |
| `index-boundaries` | `index-boundaries PROJECT --clip ID [--settings FILE] [--words FILE] [--map]` | Indexes cut-boundary evidence for a clip, optionally including imported word timing and a mapped report. |
| `suggest-cuts` | `suggest-cuts PROJECT --clip ID --request FILE [--words FILE]` | Reports ranked cut alternatives and editable proposals based on the request. |
| `import-srt` | `import-srt FILE` | Parses and reports subtitle cues for authoring. |
| `suggest-captions` | `suggest-captions PROJECT --attachment ID` | Reports terminology suggestions for a subtitle attachment. Review and apply selected patch operations separately. |
| `layout` | `layout SCENE [-o NEW.png]` | Resolves a Clay layout scene, reports its boxes, and optionally writes a PNG. |
| `notes` | `notes PROJECT` | Lists saved review notes for the project. |
| `note` | `note PROJECT --id ID` | Reads a saved review note by ID. |
| `review-status` | `review-status PROJECT` | Reports review state for the saved revision and input identities. |

Use the [editor manual](../guide/editor.md) for timeline mutation, audio,
caption, layout, and review examples. Use the
[scripting reference](scripting.md#automate-a-file-edit-from-python) for
optional batch automation and importing external timing.
