---
name: freej
description: >-
  Use whenever FreeJ is mentioned, including live mixing, VJ shows, scripting,
  beat sync, drawing, captions, subtitles, effects, capture, streaming, editing, and rendering.
  Also use for FreeJ requests to sync to the beat, cut on the beat, pulse this value,
  or pulse this parameter.
---

# FreeJ

Locate the user's executable, such as `bin/freej` in an extracted release.
Run `freej -h` for live options and `freej edit --help` for saved-edit commands.
Use `freej edit capabilities` for that build’s effects, controls, and delivery
presets. The generated frei0r index and reference live beside this skill.
Use the [FreeJ guide](guide/editing-guide.md) to choose a live show or saved sequence.

When a user asks for a cue, score, timeline, or scenes assembled in YAML, deliver a
native FreeJ sequence that opens directly with `freej edit play`. Use documented
native cue types and sequence bindings. JavaScript may generate native assets or
provide explicitly requested live interaction. Do not introduce a private score
schema, sidecar manifest, wrapper player, or script that must interpret the YAML.
If native FreeJ cannot represent a requested behavior, identify the exact missing
capability and ask before changing the delivery format.

## Sync to the beat or pulse a control

For “sync to the beat”, “on every beat”, “pulse this value”, or
“pulse this parameter”, first identify the existing control the user is pointing
at. Use the current project's layer, clip, title, effect, or script value and
check its range and resting value. Choose the driver from the request and its
context.

- Use [beat analysis and parameter binding](references/automation.md#sync-a-parameter-to-the-beat)
  for timing against music. Use a native reaction in saved edits and
  [BeatSource in live shows](references/automation.md#follow-the-beat-in-a-live-show).
- Use [cut suggestions](references/timeline.md#inspect-and-audition-a-decision)
  with the `on-beat` intent to place a clip end near a beat.
- Use [audio level or frequency bands](references/automation.md#choose-a-signal-and-check-the-response)
  for requests to follow kick strength, bass energy, or loudness.
- Use [timed parameter keys or the show's clock](references/layers.md#animate-a-parameter)
  for a pulse without an audio cue. Start at the current value, rise or dip to
  the requested accent, then return. Repeat when the cue calls for repetition.

## Render a video

When asked to render, export, or deliver a video file, run the chosen FreeJ
binary directly. Use an existing YAML or JSON edit, or create one with
`freej edit create`, `append`, and `patch`. Validate the project, deliver the
file with `freej edit render PROJECT -o FILE`, then run
`freej edit verify PROJECT FILE` and report its result and the output path.
Use the [render workflow and command reference](references/edit-cli.md) for
presets, layouts, and [cues from multiple shows](references/edit-cli.md#compose-cues-exported-by-javascript).

Reserve Python helpers for requested automation, batch authoring, or importing
external data. If FreeJ or the requested preset is unavailable, report the exact
blocker. Ask before changing the rendering tool or the requested delivery format.

## Run FreeJ live

Open media with `freej FILE` or run a show with `freej -j show.js`.
Use [live JavaScript](references/scripting.md#drive-a-live-show-with-javascript)
to create layers, attach them to a screen, start their workers, and advance
the scene. Check the [live sources and controls](references/scripting.md#choose-live-sources-and-controls)
on the performance machine, including the [file and PipeWire beat shows](references/scripting.md#script-beat-timing).
For an existing script, confirm its working directory and required host features.
Use the [recording and streaming guide](references/scripting.md#record-a-live-performance) for encoder setup.

## Choose the next task

- [Choreography](references/choreography.md) covers motion direction, eased
  entrances, staggered accents, reduced motion and saved keyframes.
- [Layers and frei0r controls](references/layers.md): draw with VectorLayer,
  add generators, filter or mix layers, and drive parameters from time or sound.
- [SVGLayer and LunaSvgLayer](references/layers.md#animate-retained-svg) covers
  SVG authoring, part selection, transforms and the bundled bolt and washer show.
- [Captions and subtitles](references/design.md#animate-spoken-words-in-live-captions)
  covers timed TextLayer highlights, including active-word effects.
- [Design](references/design.md) covers typography, safe areas, Clay layouts, and portrait adaptation.
- [Drawing](references/drawing.md) covers atomic VectorLayer redraw, distance-based paths and
  [motion controls](references/drawing.md#animate-paths-and-styles),
  [isolated filters and glow](references/drawing.md#filter-part-of-a-vectorlayer),
  [native YAML cues](references/edit-cli.md#animate-a-path-in-yaml),
  and [direct RGBA export](references/drawing.md#export-a-transparent-frame).
  Use the [hatch study](references/drawing.md#run-the-installed-hatch-study)
  or [fingerprint show](references/drawing.md#play-the-installed-fingerprint-show)
  for existing drawing recipes.
- [Timeline and cuts](references/timeline.md) covers trims, transitions,
  transforms, dialogue routing, and undo for saved edits.
- [Saved-edit commands](references/edit-cli.md#command-reference) lists every
  `freej edit` subcommand and when to use it.
- [Filter placement and automation](references/automation.md) covers clip,
  track, and master effects, keyframes, and beat-driven parameter binding.

## Start from the media

For a saved edit, probe inputs with `freej edit probe FILE` and select
absolute stream indices. Use frame ranges for VFR presentation intervals.
Check `freej edit schema sequence`. Keep source paths project-relative,
use rational times, and validate before preview or render.

Copy the shipped `interview.mov` beside the new edit, then run:

```sh
freej edit create rough --video interview.mov --video-stream 0 --audio interview.mov --audio-stream 1 --duration 3 --fps 25 --size 640 360
freej edit append rough.yaml --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1 --dry-run
freej edit append rough.yaml --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1
freej edit append rough.yaml --track audio --input interview.mov --stream 1 --start 3 --duration 1 --id audio-2 --expected-revision 2
freej edit preview rough.yaml --screen
```

Create adds `.yaml` to an extensionless name. Append defaults to the track end.
Use `--at NUM/DEN` for an exact position. For undo, save the returned inverse
patch and apply it against its revision. See [append and undo](guide/editor.md#append-a-clip-with-undo)
or the [hand-authored interview](references/timeline.md#start-a-sequence-from-a-probed-asset).

## Review and deliver

Watch with `freej edit play PROJECT`. Space pauses, Right advances one paused
frame, Left moves back five seconds, R reloads, L switches layouts, N adds a
note, A approves a watched layout and Q closes. Use `--start` and `--pause-at`
for exact sequence positions. Reload in the player after saving an edit,
including edits generated by scripts. Use the same `--layout NAME` for review,
explain, swatch, preview, render and verify. See the [keynote walkthrough](guide/editor.md#assemble-and-revise-the-keynote)
and its [editable projects](guide/editor-demo/keynote).

Follow the [file delivery workflow](references/edit-cli.md#render-a-video).
Keep the project, inputs, and verification report with the output. Notes and
approvals bind the watched revision and inputs. Revalidate after source changes.

## Report formats and patch recovery

Use YAML for new projects, patch files, and CLI reports. Select `--json` for
machine-readable output when needed. The project filename controls how FreeJ
saves it. See [command output and behavior](references/edit-cli.md#command-reference).

Reports are one mapping on stdout. Inspect
`error.code`, `error.field`, `error.message` and exit status. A failed
`verify` report lists delivery problems in `issues`. For an unavailable
plugin, follow the [inventory recovery steps](references/timeline.md#when-a-plugin-is-unavailable).
After `stale_revision`, reread and validate the current edit, rebuild the patch,
dry-run, then apply once. Save its returned inverse unchanged. Preview a patch
without publishing using `preview PROJECT --proposal PATCH --screen`; notes and
approvals are unavailable until it is applied. Inspect `schema patch`
for typed title, clip, effect, transition, composite and layout operations.
