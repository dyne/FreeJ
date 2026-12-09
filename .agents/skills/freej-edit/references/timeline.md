# Build and revise a timeline

## Start a sequence from a probed asset

Copy the shipped `interview.mov` into a fresh edit directory from
`examples/interview` in the release or `doc/editor-demo` in the checkout.
Run `freej edit probe interview.mov --json` to confirm video stream 0 and
audio stream 1. Save this project as `rough.json` beside the movie.

```json
{
  "format": "freej-edit", "version": 2, "revision": 1, "id": "rough",
  "assets": [{"id": "interview", "path": "interview.mov"}],
  "tracks": [{"id": "picture", "kind": "video"}, {"id": "audio", "kind": "audio"}],
  "clips": [
    {"id": "video-1", "asset": "interview", "track": "picture", "stream": 0,
     "at": {"num": 0, "den": 1},
     "range": {"unit": "time", "start": {"num": 0, "den": 1}, "end": {"num": 3, "den": 1}},
     "fade_in": {"num": 0, "den": 1}, "fade_out": {"num": 0, "den": 1},
     "transform": {"fit": "fit", "rotation": 0, "crop": null}},
    {"id": "audio-1", "asset": "interview", "track": "audio", "stream": 1,
     "at": {"num": 0, "den": 1},
     "range": {"unit": "time", "start": {"num": 0, "den": 1}, "end": {"num": 3, "den": 1}},
     "fade_in": {"num": 0, "den": 1}, "fade_out": {"num": 0, "den": 1}, "transform": null}
  ],
  "canvas": {"width": 640, "height": 360}, "cadence": {"num": 25, "den": 1},
  "audio": {"sample_rate": 48000, "channels": 2}
}
```

```sh
freej edit validate rough.json
freej edit play rough.json --pause-at 00:00:02
```

For other footage, set ranges from the selected streams' source clocks.
Use `probe --video-stream I --frames START:END` for exact video frame
boundaries. Omit the unused clip and track for picture-only or audio-only
work. An audio-only sequence has a black canvas for titles and effects.

## Make a two-shot wipe

Use the [editing guide](../guide/editing-guide.md#read-the-saved-wipe) to find the
same cards in Git and in an extracted release, then validate, inspect, play,
render, and verify the saved edit.

A transition reads source handles on either side of an adjacent cut. At 25 fps,
an overlap of N frames is `{"num":N,"den":25}`. One sampled overlap frame
selects B. Use ordered occurrence IDs and the mixer's actual numeric progress
control. Change `from`, `to`, or `easing` (`linear` or `ease-in-out`) to adjust
how it progresses. Revalidate the handles after changing a trim or overlap.

## When a plugin is unavailable

Try `../../bin/freej edit validate unknown-plugin.json --json` from that same
directory. It exits 2 with `error.code: unavailable_effect` and identifies
`/transitions/0/plugin`; no render is produced. Check `capabilities.json` and
the inventory's registration/rejection reasons. Choose an available mixer of
the correct arity and supported transition context, then map its actual numeric
progress control and revalidate a copy. Install a matching runtime if the edit
requires that exact ID. Do not silently substitute a filter or search a source
checkout for a module: the bundled profile ignores external plugin directories.
For `directory:<digest>` IDs, use that installed provider's exact IDs rather
than assuming a `builtin:` alias. Leave a failed candidate and existing output
unchanged until the replacement edit validates.

## Edit clips and tracks

Inspect `freej edit schema sequence --json` when authoring a project. Assets identify local files, tracks identify roles, and each clip selects exactly one track and one absolute container stream index from `probe --json`. Give each entity a globally unique ID. Reuse an asset across clips of either kind. Sequence is the elapsed time in the edit and the rational `at` places the clip on that clock. Source is the original stream clock and a trim selects an interval on it. Ranges include their start and exclude their end.

| Desired edit | How to express it |
|---|---|
| Assemble shots | Place clips end to end on a video track. Use a source range in seconds or presentation-order frames. Black and silence fill gaps. |
| Dissolve | Overlap an incoming and outgoing picture. Give the incoming clip a fade-in as long as the overlap. Track order runs bottom to top, then clip order within each track. |
| Reframe or animate | Set crop in source pixels, fit/fill and quarter-turn rotation. Use transform controls for opacity, x, y or scale. Check the composed frame with explain and swatch. |
| Make a J or L cut | Use independent picture and dialogue clips. Trim or move one while maintaining the other's source handles. Audio range units are time. |
| Mix dialogue and music | Add separate audio tracks. Control gain, mute, delay and master gain. For ducking, attach a duck object on music with tap pre:dialogue, threshold, reduction and rational attack/release. |
| Finish keynote speech | Set the speech track's `mix` to `{"gain_db":11,"limiter":true}`, the clip's `at` to five seconds, `fade_in` to 2/25 and `fade_out` to 1/2 in rational seconds. The linked 0.79 peak ceiling precedes the clip fades. Inspect the result with `edit audio-tap PROJECT --tap master --frame FRAME --json` and listen with `edit play`. |
| Fade the finished picture | Set the sequence's `picture_fade_out` to `{"num":1,"den":2}`. Inspect `picture_gain` with `edit explain` and review either layout in `edit play`. The artwork, slide and captions fade together. |
| Replace production audio | Set the replacement track's mix.replace to the old track ID. This changes routing for the entire project. For a local replacement, edit clip ranges and fades. |

## Inspect and audition a decision

Use these commands with the matching IDs from the project. They report YAML
by default. Open the saved
sequence with `freej edit play PROJECT` to watch through an edit in a window.

| Command after `freej edit` | What to inspect |
|---|---|
| `audio-tap PROJECT --tap master --frame N` | Per-channel peak, RMS and PCM digest. Compare source:CLIP, pre:TRACK, post:TRACK and master to locate a mix change. |
| `index-boundaries PROJECT --clip ID --map` | Source picture changes, fades, silence or transients and their project times. Use --words FILE for supplied word alignments matching the stream and source digest. |
| `suggest-cuts PROJECT --clip ID --request FILE` | Ranked end trims with exact requested/resolved times, evidence, patch and inverse. Consult schema suggestions for nearest, preserve-dialogue, after-fade and on-beat intents. Preserve no_match and beat abstentions. |
| `preview PROJECT --around ID -o REVIEW` | Stills, contact sheet, short A/V and sample ranges at a clip's start. Use --around-end for the exit. Use --context-frames to adjust the lead-in and tail. |
| `explain PROJECT --frame N` | Active source picture, project and sample timing, title bounds and evaluated controls at that tick. |
| `swatch PROJECT --frame N -o DIRECTORY` | Before/after effect stills and readback. For motion or a suspected audio glitch also play the A/V preview. |

For a requested two-frame move at 25 fps, add exactly 2/25 seconds to the existing placement. A trim changes the selected source range. A split takes an absolute project time and a fresh right-hand clip ID. End-trim suggestions leave other clips in place. A ripple edit requires coordinated moves for the downstream clips.

Save the chosen candidate's patch to a file. Preview it in memory, then apply the same revision-checked patch when the edit is selected.

```sh
freej edit patch rough.yaml --patch choice.yaml --dry-run
freej edit preview rough.yaml --around-end video-1 --proposal choice.yaml -o alternative
freej edit patch rough.yaml --patch choice.yaml > applied.yaml
```

Save the returned inverse object for undo. Applying an inverse advances the revision. The patch schema supports move, trim, split, restore_split and set_caption. See [Typeset source-relative captions](design.md#typeset-source-relative-captions) for cue edits. After `stale_revision`, rerun `validate` and reconsider the operations against the current saved revision before dry-running an updated patch. For manual title or routing changes, edit the project, increment `revision`, validate and reopen the saved edit. A script can also write a new variant beside the original to preserve relative asset paths.
