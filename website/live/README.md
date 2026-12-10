# FreeJ WASI for browsers and Node

This package renders live RGBA frames with SpiderMonkey, FreeJ's Cairo vector
painter, and 172 CPU frei0r effects. OpenGL and OpenCV are excluded.
The WASI module has no preopened filesystem or browser DOM. Vector drawing,
frei0r generators, filters, mixers, and alpha compositing are available.
Native movie, image, audio, text and device layers are outside this runtime.

## Run the examples

Extract the package and serve the directory over HTTPS or local HTTP:

```sh
python3 -m http.server 8000
```

Open `http://localhost:8000/examples/`. The page has a scene from an inert
HTML script element and a scene fetched from a file on the same origin.
The <a href="./examples/controls.html">interactive example</a> uses mouse and touch input,
page controls, and a timed loop.
The <a href="./examples/svg.html">retained SVG example</a> rotates the named bolt in its
embedded artwork and recolors the square when you click it. Its
<a href="./examples/bolt-washer.svg">SVG source</a> shows the anonymous shank
and the washer's two contours under the named bolt group.
The liquid emblem scene is also included as `examples/liquid-emblem.js`.

Node 24 runs the same scene without a native FreeJ installation:

```sh
node examples/render-node.mjs examples/scene.js frame.rgba 1.25
node examples/render-node.mjs examples/retained-svg.js svg-frame.rgba 0.5
```

The example writes one 320 × 192 frame as tightly packed straight-alpha RGBA
bytes, in top-to-bottom row order.

## Embed a scene in HTML

Put the package files on the same origin as the page. Serve the `.mjs` files
as JavaScript. Keep the player, worker, and Wasm module in the same directory.

```html
<canvas id="output" width="320" height="192"></canvas>
<script id="show" type="application/freej+javascript">
  function scene(frame, seconds) {
    const ink = frame.vector(g => {
      g.color(0x20b0a0ff);
      g.circle_fill(160, 96, 42 + 12 * Math.sin(seconds * 3));
    });
    return Math.floor(seconds) % 2 ? frame.filter(ink, "invert0r") : ink;
  }
</script>
<script type="module">
  import { playFreej } from "./player.mjs";
  const player = playFreej(document.querySelector("#output"), document.querySelector("#show"));
  window.addEventListener("pagehide", () => player.stop(), { once: true });
</script>
```

For a file, change the inert script element to:

```html
<script id="show" type="application/freej+javascript" src="/scenes/show.js"></script>
```

`playFreej(canvas, scene, options)` also accepts
`{text: "..."}` or `{url: "..."}` as its scene argument. URLs resolve against
the page and must match its scheme, hostname and port. It starts immediately.
Scene JavaScript runs in SpiderMonkey. The page supplies time and presents
completed frames on its canvas.

## Control playback from your page

Use `createFreejPlayer(canvas, scene, options)` to start only when your app
calls `play()`. Both constructors return the same controls. They work with
page buttons, a framework component, or calls from your own JavaScript.

```js
import { createFreejPlayer } from "./player.mjs";

const canvas = document.querySelector("#output");
const player = createFreejPlayer(canvas, {url: "./scenes/show.js"}, {
  fps: 25,
  duration: 8,
  loop: true,
  onEnded: () => console.log("Finished")
});

document.querySelector("#play").onclick = () => player.play();
document.querySelector("#pause").onclick = () => player.pause();
document.querySelector("#stop").onclick = () => player.stop();
document.querySelector("#loop").onchange = event => player.setLoop(event.target.checked);
window.addEventListener("pagehide", () => player.stop(), {once: true});
```

| Option or control | Behavior |
| --- | --- |
| `play()` | Starts a fresh scene after construction or stop. Resumes the current scene and time after a pause. |
| `pause()` | Freezes the displayed frame and scene clock. Keeps the worker and scene state for resume. |
| `stop()` | Releases the worker and resets playback. The last displayed frame stays on the canvas. |
| `fps` | Target frame rate from 1 to 60. Defaults to 25. |
| `duration` | A positive duration in seconds. Omit it for continuous playback. |
| `loop`, `setLoop(enabled)` | Loop across the duration, or let playback end there. Defaults to false. Looping requires a duration. The clock wraps to the start, and scene variables and effect state carry over. |
| `onFrame(seconds)` | Called after each frame is painted, with the time passed to the scene. |
| `onEnded()` | Called when a timed scene finishes with looping disabled. |
| `onError(error)` | Called when scene loading or rendering fails. Defaults to `console.error`. |

## Send mouse and touch input

Enable `pointer: true` to forward canvas Pointer Events from a mouse, pen, or
touchscreen. Put any border or padding on a wrapper so the canvas bounds match
its drawing area. Use `touch-action: none` on the canvas if it should consume
touch gestures that would normally scroll the page.

```js
import { playFreej } from "./player.mjs";

const player = playFreej(document.querySelector("#output"), {url: "./scenes/show.js"}, {
  pointer: true
});

// The page can also send an action from a button or another control.
document.querySelector("#center").onclick = () =>
  player.sendPointer({type: "click", x: 160, y: 96});
```

The scene receives events in `frame.pointerEvents`, in arrival order, once
per frame. The actions are `pointerdown`, `pointermove`, `pointerup`,
`pointercancel`, and `click`. The `x` and `y` coordinates are in canvas pixels
from the top left, even when CSS scales the canvas. Events also carry the
browser's `pointerId`, `pointerType` (`"mouse"`, `"pen"`, `"touch"`, or
`""`), `button`, and `buttons`. For manual input these fields default to
`0`, `""`, `-1`, and `0`. Manual events work independently of the
`pointer` option. `sendPointer()` returns false while stopped or paused.
Consecutive moves from the same pointer are combined. The queue keeps up
to 256 events and drops the oldest if full.

```js
let x = 160, y = 96, color = 0x37c8bcff;
function scene(frame, seconds) {
  for (const event of frame.pointerEvents) {
    x = event.x;
    y = event.y;
    if (event.type === "click")
      color = color === 0x37c8bcff ? 0xf29d54ff : 0x37c8bcff;
  }
  return frame.vector(g => {
    g.color(color);
    g.circle_fill(x, y, 18 + 5 * Math.sin(seconds * 2));
  });
}
```

## Scene API and layers

Define a synchronous `scene(frame, seconds)` function and return a layer from
that frame. The first playback frame has time 0. A layer covers
`frame.width × frame.height`. Both dimensions must be multiples of 8 between
8 and 1024. A frame can build up to 16 layers, effects, and composites in total.

| Operation | Return value and arguments |
| --- | --- |
| `frame.vector(draw)` | A VectorLayer. The synchronous `draw(g)` callback starts with a transparent Cairo surface. |
| `frame.svg(asset)` | An SVG layer for the current frame. Construct `new SvgAsset(xml)` once per scene and keep its editable parts. |
| `frame.generator(id, controls = {})` | A GeneratorLayer rendered by the named frei0r generator. |
| `frame.filter(layer, id, controls = {})` | A new layer with one frei0r filter applied to the input. Leave the call out to remove that pass. |
| `frame.mix(id, layers, controls = {})` | A new layer produced by a two- or three-input frei0r mixer. The input array supplies the plug-in's input order. |
| `frame.over(background, foreground, opacity = 1)` | A new layer with source-over alpha compositing. Opacity is in `[0, 1]`. |

Layer handles are valid for their current frame. The same effect in the same
call slot retains its state between frames. Controls left out of later frames
keep their previous values until the slot changes. An effect can be referred
to by its registry ID or by prefixing it with `builtin:`. All controls use
the stable IDs `p1`, `p2`, and so on listed below.

See the <a href="./svg-reference.md">SVG layer and element reference</a> for
part selection, paint and geometry edits, coordinate spaces, and snapshots.

| Type | JavaScript value |
| --- | --- |
| Boolean | `true`, `false`, or a number in `[0, 1]` |
| Number | A number in `[0, 1]` |
| Color | `[red, green, blue]`, each component in `[0, 1]` |
| Position | `[x, y]`, each coordinate in `[0, 1]` |
| String | A string, up to 4096 UTF-8 bytes |

### VectorLayer drawing target

Coordinates and lengths are in pixels. Angles and rotations are in radians.
Colors are numeric `0xRRGGBBAA` values or `r, g, b, a` byte arguments
where supported. `fill()` and `stroke()` use the current color.

| Purpose | Operations |
| --- | --- |
| Clear and color | `clear([rgba])`, `color(rgba)` or `color(r,g,b[,a])`, `push_color()`, `pop_color()` |
| Paths | `beginPath()`, `moveTo(x,y)`, `lineTo(x,y)`, `quadraticCurveTo(cx,cy,x,y)`, `bezierCurveTo(c1x,c1y,c2x,c2y,x,y)`, `closePath()`, `rect(x,y,w,h)`, `arc(x,y,r,start,end)` |
| Painting | `fill()` or `fill(r,g,b[,a])`, `stroke()` or `stroke(r,g,b[,a])`, `fillRect(x,y,w,h)`, `circle_fill(x,y,r[,rgba])`, `erase()`, `trimStroke(start,end[,offset])` |
| Stroke and fill styles | `setFillRule("nonzero" or "evenodd")`, `setLineWidth(w)`, `setLineCap("butt", "round", or "square")`, `setLineJoin("miter", "round", or "bevel")`, `setMiterLimit(n)`, `setLineDash(lengths[,offset])`, `setDashOffset(offset)` |
| Transforms | `save()`, `restore()`, `translate(x,y)`, `scale(x,y)`, `rotate(angle)`, `transform(xx,yx,xy,yy,x0,y0)` |
| Clip, groups and masks | `clip()`, `beginGroup()`, `endGroup([opacity])`, `beginMask()`, `endMask()`, `blurMask(radius)` |
| Gradients | `beginLinearGradient(x0,y0,x1,y1)`, `beginRadialGradient(x0,y0,r0,x1,y1,r1)`, `addGradientStop(position,rgba)`, `useGradient()` |

### Low-level JavaScript

Import `createSceneRuntime` from `scene-runtime.mjs` to render on demand.
Pass a compiled `WebAssembly.Module`. In Node, pass a `node:wasi` Preview 1
instance as the second argument. In the browser the default is the bundled
WASI host. A runtime supports one `load(source, width, height)` call.
`frame(seconds)` returns a new `Uint8ClampedArray` of straight RGBA pixels.
`effects()` returns the same machine-readable registry as `effects.json`.

Build recipes, dependency pins, and source are in the
[FreeJ repository](https://github.com/dyne/freej).
