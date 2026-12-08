# Two-shot transition cards

From the extracted archive root, read
`.agents/skills/freej-edit/references/timeline.md` → **Make a two-shot wipe**,
then the filter placement in `automation.md` and the live fader/composites in
`scripting.md`. All commands use this archive's `bin/freej`; no Python,
FFmpeg, external module or checkout is needed to run them.

`A.mov` and `B.mov` are 30 original solid-color frames at 25 fps, 32×16.
`A.png`, `B.png` and `foreground.png` are original RGBA cards. `join.json`
selects 15 frames of each with real source handles and a five-frame wipe.
`filter-a.json` inverts A before mixing; `filter-output.json` inverts the
finished track. `unknown-plugin.json` intentionally fails validation.

`fader.js` sweeps A→B. `dip.js`, `backdrop.js` and `print.js` run the three
shared recipes for 25 frames. Their controls are at the top of each file.
The `../lib` helpers and sibling `../scripting-picture.md` and
`../scripting-recipes.md` explain their APIs offline.

These cards and project/show examples are dedicated to the public domain
under CC0 1.0 (the full text is in `LICENSE-CC0.txt`), with no third-party media. Maintainers can regenerate the cards
and projects using `generate-assets.py` in the source tree (Python/FFmpeg).
