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
