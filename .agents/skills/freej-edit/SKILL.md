---
name: freej-edit
description: Edit FreeJ sequences and live shows with VectorLayer, frei0r generators, filters and mixers, animated and audio-reactive controls, timeline review and verified delivery.
---

# Edit with FreeJ

Start with the [editing guide](guide/editing-guide.md). It distinguishes saved
sequences from JavaScript shows, locates the files in Git and the archive,
and walks through the two-shot wipe, filter placement, and live and saved recipes.

1. Locate the user's executable. An extracted static release has `bin/freej`.
   Run `freej edit --help` and `freej edit capabilities` against those
   exact bytes. Use its effect IDs, kinds, supported contexts and parameter
   domains. Installation generates `references/frei0r-index.md` and the complete
   `references/frei0r-reference.md` beside this skill from that binary.
2. Probe each input with `freej edit probe FILE`. Select absolute stream
   indices. Use `--video-stream I --frames START:END` for VFR presentation
   intervals. Read `freej edit schema sequence` before authoring a project.
3. Keep source paths relative to the project and times as integer rational
   pairs. Validate, inspect frames before/at/after the join, and audition its
   picture and sound. Use fresh output destinations.
4. Render the saved revision, then verify the resulting file against that
   same project, inputs, preset and selected layout. Report skips explicitly.

## Start from the media

Copy the shipped `interview.mov` beside the new edit, then run:

```sh
freej edit create rough --video interview.mov --video-stream 0 --audio interview.mov --audio-stream 1 --duration 3 --fps 25 --size 640 360
freej edit append rough.yaml --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1 --dry-run
freej edit append rough.yaml --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1
freej edit append rough.yaml --track audio --input interview.mov --stream 1 --start 3 --duration 1 --id audio-2 --expected-revision 2
freej edit preview rough.yaml --screen
```

Create adds `.yaml` to an extensionless name. Append defaults to the track end.
Use `--at NUM/DEN` for an exact position. Save the fields under `inverse` as a
patch and run `freej edit patch rough.yaml --patch undo.yaml`.
Apply undo against its returned revision. Create never
overwrites. See [native assembly](guide/editor.md#create-a-sequence-from-local-media)
and [append and undo](guide/editor.md#append-a-clip-with-undo).

## Choose the next task

- [Timeline and cuts](references/timeline.md): trims, transitions, transforms,
  dialogue routing, patch proposals and inverse recovery.
- [Filter placement and automation](references/automation.md): clip versus
  finished picture, titles, keyframes, captions and soundtrack reactions.
- [Layers and frei0r controls](references/layers.md): draw with VectorLayer,
  add generators, filter or mix layers, and drive parameters from time or sound.
- [JavaScript host and Python helpers](references/scripting.md): live faders,
  composite recipes and generated edits. Set `SKILL` to this directory;
  Python helpers accept the chosen executable through `FREEJ_BIN`.
- [Design](references/design.md): typography, safe areas, Clay layouts and
  portrait adaptation. [Drawing](references/drawing.md): native marks, cue
  export and replay; [hatch study](references/drawing.md#run-the-installed-hatch-study)
  and [fingerprint show](references/drawing.md#play-the-installed-fingerprint-show).

## Review and deliver

Watch with `freej edit play PROJECT`. Space pauses, Right advances one paused
frame, Left moves back five seconds, R reloads, L switches layouts, N adds a
note, A approves a watched layout and Q closes. Use `--start` and `--pause-at`
for exact sequence positions. Use the same `--layout NAME` for review,
explain, swatch, preview, render and verify. See the [keynote walkthrough](guide/editor.md#assemble-and-revise-the-keynote)
and its [editable projects](guide/editor-demo/keynote).

`freej edit preview PROJECT --screen` opens that player. Rehearse a trusted
local script with `freej edit preview --show show.js --screen`; native recording
and streaming are disabled, while scripts retain ordinary program access.
For files and complete delivery:

```sh
freej edit validate rough.yaml --preset reference
freej edit preview rough.yaml --around-end video-1 -o exit-review
freej edit render rough.yaml --preset reference -o delivery.mkv
freej edit verify rough.yaml delivery.mkv --target technical
```

Keep the project and inputs with the delivery and verification report. The
reference preset uses FFV1/float PCM in Matroska. Use `webm-sdr` only when
capabilities advertises it and validation accepts the geometry/audio. Consult
[delivery limits and measured coverage](guide/editor.md#verify-the-delivered-file)
for long or large projects. Notes and approvals bind the watched revision and
inputs; revalidate after source changes.

## Report formats and patch recovery

`create`, `append`, `probe`, `explain`, `audio-tap`, `analyze`, `index-boundaries`,
`suggest-cuts`, `schema`, `layout`, `import-srt`, `suggest-captions`,
`capabilities`, `swatch`, `preview`, `render`, `verify`, `notes`, `note`, `review-status` and
`patch` print YAML reports. `validate` prints a brief YAML summary.
`play` opens an interactive window and reports a problem if it cannot start.
Use YAML for new projects and patch files. Ask for `--json` when the caller
specifically needs JSON, such as a script that parses an existing JSON response.
The project filename controls how FreeJ saves the project.

Reports are one mapping on stdout. Inspect
`error.code`, `error.field`, `error.message` and exit status. For an unavailable
plugin, follow the [inventory recovery steps](references/timeline.md#when-a-plugin-is-unavailable).
After `stale_revision`, reread and validate the current edit, rebuild the patch,
dry-run, then apply once. Save its returned inverse unchanged. Preview a patch
without publishing using `preview PROJECT --proposal PATCH --screen`; notes and
approvals are unavailable until it is applied. Inspect `schema patch`
for typed title, clip, effect, transition, composite and layout operations.
