# Mix a live show

The [editing guide](/guide/edit) runs a live fader beside the matching saved edit. Use this page when you want to explore live layouts and motion cues.

A FreeJ show is a JavaScript file. Put a picture on the screen, add another layer above it, then change their positions or effects while the engine runs. The live scheduler presents the latest available frames. V2 development centres on this video mixer, with reusable layouts, frame-based motion cues and controls you can play during a set.

## Put two layers on screen

From the directory where you [extracted the static package](/guide/start), run this example on a machine with a display.

```sh
cd freej/examples/layouts
../../bin/freej -s 960x540 -j live-layout.js
```

Watch the bars animate inside the inset while the background photograph stays still. The show reads its photographs and layout helpers from the working directory. To try your own footage, copy the example and replace the background image layer with `new MovieLayer("clip.mov")`. Keep the placement code and put the movie beside the script.

## Cue a title

From the same directory, run the transition show. Two shutters open, a caption slides in, and a line traces its border. Compare the direction of travel in the two formats.

```sh
../../bin/freej -s 960x540 -j transition-show.js
../../bin/freej -s 540x960 -j transition-show.js
```

The show measures the layout once and samples the cue by frame number. Its caption and border share a box, so they move together. Set `reducedMotion` in a copy of the script for a stationary caption fade. [Layout examples and cue fields](https://github.com/dyne/FreeJ/tree/master/doc/editor-demo/layouts)

## Script the performance

FreeJ embeds SpiderMonkey. Load helpers with `include(path)`, set the cadence with `set_fps`, and advance the show with `run()`. The host supplies movie, image and geometry layers. Live scripts can also use named title styles. For audio input, the historical `AudioJack` constructor takes a PipeWire port. Use `pw-link -o` to find a source on your system. [Scripting contracts](https://github.com/dyne/FreeJ/blob/master/doc/scripting-contracts.md) · [Native audio and effects](https://github.com/dyne/FreeJ/blob/master/doc/native-profiles.md)

The homepage print comes from the bundled two-ink show. Its geometry layer draws fingerprint ridges in two passes over a moving paper layer. In live mode the arrow keys scrub the reveal and J/L shift the rust-coloured impression. [Drawing score and controls](https://github.com/dyne/FreeJ/blob/master/.agents/skills/freej/references/drawing.md)

## Animate SVG artwork

Give moving groups stable IDs in the exported SVG. In a native show, load it
once with `new SVGLayer(width, height)` or `new LunaSvgLayer(width, height)`.
The bolt and washer example finds a named group and an anonymous shank,
rotates the shank about its own pivot, and changes the square's paint.
From the extracted static package, run:

```sh
cd freej/examples/svg
../../bin/freej -s 320x192 -j bolt-washer.js
```

The [browser version](/guide/browser#animate-svg-artwork) shows the same
source artwork, with the transparent washer hole and links to the API.
