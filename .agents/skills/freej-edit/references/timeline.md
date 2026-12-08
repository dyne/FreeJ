# Build and revise a timeline

## Make a two-shot wipe

From an extracted static archive, start at its `freej` root. This complete
exercise needs only the shipped assets, a shell and that archive's executable.
The tiny color cards make direction and placement easy to inspect. Use a fresh
extraction or remove only your own previous output directories before repeating.

```sh
cd examples/transitions
../../bin/freej edit capabilities --json > capabilities.json
../../bin/freej edit probe A.mov --json > shot-a.json
../../bin/freej edit probe B.mov --json > shot-b.json
../../bin/freej edit validate join.json --json > validated.json
../../bin/freej edit explain join.json --frame 15 --json > midpoint.json
../../bin/freej edit swatch join.json --frame 12 -o before-join --json
../../bin/freej edit swatch join.json --frame 13 -o first-overlap --json
../../bin/freej edit swatch join.json --frame 15 -o midpoint --json
../../bin/freej edit swatch join.json --frame 17 -o last-overlap --json
../../bin/freej edit swatch join.json --frame 18 -o after-join --json
../../bin/freej edit preview join.json --around shot-b --context-frames 5 -o join-review --json
../../bin/freej edit render join.json --preset reference -o join.mkv --json
../../bin/freej edit verify join.json join.mkv --target technical --json > verified.json
```

Open the skill's generated `references/frei0r-index.md`, find **wipe-left**,
then read `builtin:sleid0r_wipe-left` in `frei0r-reference.md`. Compare it with
`capabilities.json`: it is a `mixer2` with two ordered inputs and numeric `p1`
in `[0,1]`. Use its transition context, construction limits and evaluation
metadata. IDs, provider/build identity and supported controls come from the
installed binary; a filename or display name alone does not select a plugin.

`join.json` has A then B on one video track. Each selected shot lasts 15/25
seconds; the cut is at 15/25 seconds (0.6s). Their source ranges `[5,20)` leave
real media handles on both sides. `overlap: {"num":5,"den":25}` means 0.2s,
five output frames centered on the cut. The continuous interval is `[0.5,0.7)`;
sampled frames 13–17 have progress 0, .25, .5, .75, 1. This record leaves the
clips adjacent and reads the handles; do not manually overlap their placements.
At 25 fps, change an overlap of N frames to `{"num":N,"den":25}` and revalidate
its handles. One sampled overlap frame selects B.

`inputs: ["shot-a","shot-b"]` binds A at progress 0 and B at 1. **wipe-left**
moves the boundary left: B enters from the right. To change direction use the
exact available `builtin:sleid0r_wipe-right`, `-up` or `-down` ID and inspect
again. For a different progression adjust `from`, `to` or `easing` (`linear`
or `ease-in-out`), preserving a numeric progress parameter. The `mixers` entry
in `midpoint.json` identifies the evaluated .5 control and interval.

Open each swatch's `after.bmp`. All colors below are exact RGB at zero-based
coordinates; alpha is opaque. The reference render has 30 pictures and no sound.

| Project / frame | Pixel (0,8) | Pixel (31,8) |
|---|---|---|
| `join.json` / 12, 13 | (192,32,16) | (192,32,16) |
| `join.json` / 15 | (192,32,16) | (16,64,224) |
| `join.json` / 17, 18 | (16,64,224) | (16,64,224) |
| `filter-a.json` / 15 | (63,223,239) | (16,64,224) |
| `filter-output.json` / 15 | (63,223,239) | (239,191,31) |

At midpoint, columns 0–15 are A and 17–31 are B. The native wipe antialiases
column 16: its RGB is `(104,48,120)`; filtering A gives `(40,144,232)` there,
and filtering the finished output gives `(151,207,135)`. On a desktop, scrub directly:

```sh
../../bin/freej edit play join.json --pause-at 00:00:00
```

Press Right 15 times to scrub to midpoint at sequence 00:00:00.600 (frame 15).
The launch time flags accept whole `HH:MM:SS` values; use paused frame steps
for a subsecond position. Right advances one frame, Space plays, Q closes. Watch
`join-review/preview.mkv` and its contact sheet around the join. The file
commands above work headlessly. Compare the [two filter placements](automation.md#filter-a-before-the-wipe-or-filter-the-finished-output)
and [live fader/composites](scripting.md#run-the-installed-fader-and-composites).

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

Use these commands with the matching IDs from the project. `preview` accepts
`--json` and the other commands in the table require it. Open the saved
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
freej edit patch rough.json --patch choice.json --dry-run --json
freej edit preview rough.json --around-end video-1 --proposal choice.json -o alternative --json
freej edit patch rough.json --patch choice.json --json > applied.json
```

Save the returned inverse object for undo. Applying an inverse advances the revision. The patch schema supports move, trim, split, restore_split and set_caption. See [Typeset source-relative captions](design.md#typeset-source-relative-captions) for cue edits. After `stale_revision`, rerun `validate` and reconsider the operations against the current saved revision before dry-running an updated patch. For manual title or routing changes, edit the project JSON, increment `revision`, validate and reopen the saved edit. A script can also write a new variant beside the original to preserve relative asset paths.
