# Two-shot transition cards

Start with the editing guide at `doc/editing-guide.md` in Git or
`examples/editing-guide.md` in the extracted archive. It explains which files
to open and runs each example from the directory containing the cards.

In Git this directory is `doc/editor-demo/transitions`. The static archive
puts it in `examples/transitions`. The JavaScript examples load shared
helpers from `../lib` in both layouts.

`A.mov` and `B.mov` are 30 original solid-color frames at 25 fps, 32×16.
`A.png`, `B.png` and `foreground.png` are original RGBA cards. `join.json`
selects 15 frames of each with real source handles and a five-frame wipe.
`join.yaml` describes the same timeline and opens directly in `freej edit`.
`filter-a.json` inverts A before mixing; `filter-output.json` inverts the
finished track. `unknown-plugin.json` intentionally fails validation.

`fader.js` sweeps from A to B. `dip.js`, `backdrop.js` and `print.js` run the
three shared recipes for 25 frames. Their controls are at the top of each file.
`save-dip.js` reads the saved wipe as a template and prints JSON for a five-frame
dip you can render with `freej edit`.

These cards and project/show examples are dedicated to the public domain
under CC0 1.0. The full text is in `LICENSE-CC0.txt`. Maintainers can regenerate
the original media and projects with `generate-assets.py` in Git using Python
and FFmpeg.
