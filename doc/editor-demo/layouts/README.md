# Archive layout show

From this installed demo directory, run either composition with the bundled
photos and font. The gallery cycles through a split spread, a cover, a contact
sheet and a lower third over a photograph.

```sh
freej -s 960x540 -j layout-show.js
freej -s 540x960 -j layout-show.js
```

In a source checkout, include `doc/editor-demo/layouts/layouts.js` in your own script.
Pass `tests/editor/fonts/DejaVuSans.ttf` as `assets.font` and the two photographs
in `doc/images` as `assets.piksel` and `assets.wintercamp`. In a static release
the complete demo is in `examples/layouts`. Use the same templates in either
host by serializing the returned scene with `JSON.stringify`. The input paths
are relative to the script's working directory in a live show and relative to
the saved JSON scene in the editor CLI.

For a live picture-in-picture composition, run `freej -s 960x540 -j live-layout.js`
from this directory. The background and animated inset are separate layers. To put
a movie in the background, replace the image constructor with
`new MovieLayer("clip.mov")`. The placement code stays the same.

## Motion cues

Run `freej -s 960x540 -j transition-show.js` or switch to `540x960`. The two
shutters part to reveal the photograph. A caption slides in, a spark draws its
border, the caption fades away, and the shutters close. In portrait the shutters
travel vertically. Set `reducedMotion` in the show for a stationary caption fade
and a static border.

Include `motion.js` to reuse `layoutTransition(viewport, box, cue)`. It returns
a function of the absolute frame number. Pass the sampled box to `layer.place`.
Use the same box for the caption and its border to keep them registered. Measure
your layout and rasterize static artwork once. Rebuild cues after a viewport resize.

| Cue field | Meaning |
| --- | --- |
| `at` | First frame of the cue, default 0. Earlier frames are invisible. |
| `enter`, `exit` | Each has a duration in `frames`, an optional viewport `edge` (left, right, top, bottom), `fade`, and `ease`. Omit the edge for a fade in place. |
| `hold` | Frames at rest between phases. Required with an exit. Omit both hold and exit to stay on screen. |
| `ease` (inside a phase) | `linear`, `ease-in`, `ease-out`, or `ease-in-out`. Entrance defaults to ease-out and exit to ease-in. |
| `reducedMotion` | Keeps the box stationary while preserving the cue's fade and timing. |

Entrance, hold and exit start at `at`, `at + enter.frames` and
`at + enter.frames + hold`. The final boundary is invisible. A zero-duration
phase cuts immediately. Sample frames in reverse to close an opening, or offset
two cues for a stagger. Use `traceLayoutBorder(layer, progress)` on its own
transparent GeometryLayer with the SRCALPHA blit. Progress from 0 to 1 draws
one clockwise circuit, with a bright tip until the path finishes.

For a monitor that expands to full bleed, sample
`interpolateLayoutBox(boxes.inset, boxes.stage, progress)` and pass the result
to the playing movie's `place` method. Progress runs from 0 to 1 and can
also come from a controller or an audio envelope.
