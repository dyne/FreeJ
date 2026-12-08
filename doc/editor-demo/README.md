# River at dawn

For a first transition, use the smaller two-shot color-card exercise in the
installed `freej-edit` skill's `references/timeline.md` (**Make a two-shot wipe**).
The static archive ships its media, saved edits and four bounded live scripts
under `examples/transitions`. The walkthrough compares input and finished-output
filtering and uses only the packaged `bin/freej` for preview/render/verify.

The installed recipe edits an illustrated interview with a synthetic voice
and an original music bed. It needs Python 3.11 or newer and the packaged
FreeJ CLI, font and Brightness effect. The two input media files sit beside
the recipe. Rendering and verification run without display, audio device or
network services.

Run this command from any directory for the extracted static release.

```sh
python3 freej/examples/interview/interview.py --output ./review --cache ./review-cache
```

For a normal installation, substitute the FreeJ installation prefix.

```sh
python3 PREFIX/share/doc/freej/editor/demo/interview.py --output ./review --cache ./review-cache
```

Open `review/contact-sheet.html` for the two final videos and the two A/V
join windows for each revision. Play both join windows. The dialogue and
ducked music continue across the picture edits. The machine report
`review/review.json` records presets, render and verification results,
commands, cache decisions and time to the first cut preview.

The exit windows start six frames before their cuts, in the pause after
the opening line. The return windows have ten frames of lead-in. Each
window carries the corresponding PCM samples from the full reference.

The recipe splits the speaking shot at 136/25 seconds. The first revision
exits at 64/25 seconds during a dialogue pause. The second exits two frames
later, at 66/25 seconds, and increases the bass-to-brightness gain from 0.65
to 1.05. The return cut, dialogue, music, ducking, titles and captions retain
their timing. The second revision's inverse trim lives in
`decisions/revision-2-exit.inverse.json`. Apply it to a disposable copy
beside the media with `edit patch`, then restore the gain to 0.65. The saved
first revision is also available.

Compatibility provides both the WebM delivery and an exact FFV1/PCM
reference per revision. Static uses its reference delivery. A fresh run
with `--clean` skips the asset report, analysis and preview caches. Run
again with the original `--cache` and an unused `--output` to measure a warm
repeat. The early exit window depends on both changes. The return window
can reuse its rendered A/V and stills when its active clips, audio history
and resolved effect controls match. Source analysis uses a per-run working
cache. Review documents and final exports are created for the current run.

## CLI reference

Use the installed `freej edit --help` for syntax. The `decisions` directory
contains the split patch, source dialogue index, exact requests, suggestions
and inverse patches.

| Action | CLI |
|---|---|
| List the asset streams | `freej edit probe interview.mov --json` |
| Check the project and controls | `freej edit validate revision-1.json --json` |
| Inspect dialogue gaps | `freej edit index-boundaries revision-1.json --clip voice --json` |
| Rank an exact exit | `freej edit suggest-cuts revision-1.json --clip outgoing --request decisions/revision-2-request.json --json` |
| Apply the suggested trim | `freej edit patch revision-1.json --patch decisions/revision-2-exit.patch.json --json` |
| Audition the return | `freej edit preview revision-2.json --around return -o return-window --json` |
| Render for sharing | `freej edit render revision-2.json --preset webm-sdr -o delivery.webm --json` |
| Verify the delivered file | `freej edit verify revision-2.json delivery.webm --json` |

Run these commands from a disposable copy of the review directory if you
want to edit the saved projects. On compatibility, set `HOME` to an isolated
directory and copy the packaged `brightness.so` into its `.freej/plugins`
directory before working with the project directly. The recipe creates that
environment automatically.

## Fixture provenance

`interview.mov` contains original illustrations, original dialogue and
synthetic speech generated from that dialogue using CMU Flite's SLT voice.
`river-bed.wav` is an original synthesized chord and bass line.
The demonstration pictures, written dialogue and music are available under CC0 1.0.
[CMU Flite notices](https://github.com/festvox/flite/blob/master/COPYING) · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/)

`tests/editor/generate_demo_fixtures.py` reproduces the media with Flite,
pycairo and FFmpeg. These are fixture-generation tools. The installed
font and compatibility effect include their respective notices.


## Landscape and portrait design study

Run `python3 examples/interview/design_study.py --freej ./bin/freej --output river-design`
from the extracted runtime. This second edit keeps the field recordist's
words prominent and moves the picture with the music. Both formats share a
palette and two type roles. The portrait reframes the speaker and wraps the
quotes to a shorter measure. Each delivery has a review report naming the
longest quote, busiest sampled background and strongest bass accent.
