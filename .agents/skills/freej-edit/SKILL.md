---
name: freej-edit
description: Use FreeJ to edit local video and audio, compose timelines, title and subtitle footage, audition cuts, typeset and adapt a design across aspect ratios, automate filters from FFT bands or onsets, script live shows, and render and verify deliveries.
---

# Edit with FreeJ

For a file deliverable, use the headless `freej edit` commands and save the timeline as JSON. For an interactive performance with controllers, a screen or PipeWire input, use FreeJ's JavaScript host. A Python script can author a timeline and drive the editor's JSON commands. [Scripting guide](references/scripting.md)

## Start from the media

1. Locate the user's FreeJ executable. In a static release it is `bin/freej` relative to the extracted root. Run `freej edit --help` and `freej edit capabilities --json`. Use the reported delivery presets, effect IDs and parameter domains for this binary.
2. Run `freej edit probe FILE --json` on each input. Select streams by absolute container index. Inspect rotation, sample aspect, channel count, codec availability and start time. For variable-frame-rate footage request actual presentation intervals with `--video-stream I --frames START:END`.
3. Use a version-2 sequence for multiple clips, audio, text or controls. To extract one range from a single asset, the version-1 project also supports an embedded audio stream. Run `freej edit schema --json` to list contracts and `freej edit schema sequence --json` to read one under the response's `schema` key. Older installations provide schemas in the SDK's `share/doc/freej/editor` directory.
4. To start a new sequence, set `SKILL` to the directory containing this file. For the shell commands below, add the directory containing the chosen executable to PATH. The Python helpers also accept an absolute executable path via `FREEJ_BIN`. Supply the intended excerpt length, canvas and cadence. With picture and sound from the same file, pass that path twice. For separate dialogue and music, start with one and add the other as an independent asset, track and clip.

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

Open the version-2 project with FreeJ and its local source assets. Use
`--start` to open at a chosen sequence time and `--pause-at` to stop at a
specific time on the first pass.

```sh
freej edit play rough.json --start 00:00:03 --pause-at 00:00:13
```

For a shared edit with named layouts, open the desired view with
`freej edit play rough.json --layout Portrait`. Press L or focus **Switch
layout** with Tab and activate it with Enter. Compare the layout name,
Sequence and Source in the footer. The switch preserves the paused frame
and keeps the master mix playing during review.

Read the project name, Sequence and Source below the picture. Source shows `--` on a title
without video. Press Space to pause or resume, Left to go back five seconds,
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

For a long talk, use `freej edit play rough.json --layout Portrait --start
00:29:52 --timings` to review the closing seconds. The player reads the
needed audio range. The timing report includes source validation, first
display, five-second backward seeks and peak mixer PCM.

## Deliver

Run `validate` against the requested preset, preview the selected interval or join, then render the complete saved revision and verify that file against the same project.

```sh
freej edit validate rough.json --preset reference --json
freej edit preview rough.json --around-end video-1 -o exit-review --json
freej edit render rough.json --preset reference -o delivery.mkv --json
freej edit verify rough.json delivery.mkv --target technical --json
```

Use a fresh destination for a preview bundle. Give the user the playable output, project, and the result of verification. The reference preset carries FFV1 picture and float PCM in Matroska. When capabilities advertise `webm-sdr`, validate its geometry, cadence and audio requirements and render to a .webm file. For web loudness and peak checks select the web target. A successful decode or matching duration alone cannot establish that the exported content matches the edit.

Editor commands with `--json` return one JSON object on stdout and diagnostics on stderr. On failure inspect `error.code`, `error.field` and `error.message`. For an unavailable preset or filter, consult capabilities before changing the requested delivery. For a stale revision, read the current project and recompute the patch.
