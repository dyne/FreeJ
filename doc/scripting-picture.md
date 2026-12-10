# Picture operations in JavaScript

Start with `doc/editing-guide.md` in Git or `examples/editing-guide.md` in the static archive to run a saved wipe and the corresponding live fader.

Include `lib/picture.js` from the installed JavaScript directory. `Picture.catalog()`
returns the same capability document as `freej edit capabilities --json`. IDs are
exact provider IDs such as `builtin:invert0r`; controls use one-based `pN` IDs.
Directory builds use the catalog's `directory:<digest>` IDs. Named transitions
require the bundled catalog; missing dependencies are reported by ID.

```js
include("lib/picture.js");
var output = new Screen(); // current screen
// A and B are opened, attached, running layers of the same dimensions.
var fader = 0;
var join = Picture.transition(A, B, {style: "wipe-left", progress: function () { return fader; }});
var finished = Picture.filter(join, "builtin:invert0r", {});
var clock = 0;
var trigger = new TriggerController();
trigger.frame = function () {
    finished.render(output, {frame: clock++, cadence: {num: 25, den: 1}});
};
register_controller(trigger);
// Set fader from a keyboard, MIDI or OSC callback. Hold, reverse or replace it.
// On exit remove the controller, then dispose finished and join.
```

`Picture.filter(target,id,params)` accepts a live layer, another operation's
result or an initialized screen. `Picture.mix(id,[A,B],params)` and mixer3's
`[A,B,C]` preserve explicit input order. Sources use existing generator layers;
no matte is synthesized. Each operation owns one native instance. Inputs are
immutable snapshots; a shared graph node is evaluated once per sample. Canvas
dimensions must match and satisfy the plugin's construction restrictions.

`render(screen,clock)` samples the graph and presents its full-canvas result after
the screen's ordinary layer stack. Call it from a frame callback to follow live
sources. The last sample remains visible until replaced or disposed. Only one
sample owns a screen at a time; the last successful render wins. The source
layers stay attached and their audio and worker clocks continue normally.
Layer filters precede layer transforms; a Picture graph's layer source reads
that filtered source before transforms. A screen source freshly composes the
ordinary transformed layer stack, excluding the previous Picture sample. This
permits final-picture filtering without feeding the last rendered result back
into itself. Screen input/output uses FreeJ's native packed pixel layout; the
shared frei0r adapter receives top-first BGRA bytes with straight alpha.

`sample(clock)` returns `{width,height,pixels}` for inspection, with packed BGRA
words on the supported little-endian release target. Use `render` for live
output. Clocks are nonnegative finite seconds or `{frame,cadence:{num,den}}`.
Parameters can be typed constants, live functions receiving `(seconds,clock)` when sampled, or saved controls
`{value,interpolation,keys:[{at:{num,den},value}]}`. Numeric keys support `hold`,
`linear` and `ease-in-out`; other types require `hold`. A transition's progress
has the same forms and must evaluate into `[0,1]`. `node.progress(value)` replaces
a transition fader. Generic `node.set(params)` replaces the parameter map.
Keys are ordered by exact rational time. Frame clocks also select keys exactly
and keep rational time until the final interpolation ratio. `Picture.valueAt`
evaluates a saved control with the same clock contract. Numeric seconds retain
ordinary floating-time interpolation.

Styles are `dissolve` (`builtin:xfade0r`), `wipe`/`wipe-left`, `wipe-right`,
`wipe-up`, `wipe-down` and corresponding `push` names. Wipes and pushes bind to
`builtin:sleid0r_<style>`, numeric `p1`, in the running catalog. For wipe-left,
incoming pixels enter from the right. Wipes and pushes select A at 0 and B at 1.
The native xfade0r dissolve retains its integer `/256` rounding on all channels,
including alpha and endpoint attenuation; scripts and saved edits use the same bytes.
Every style checks its catalog kind and progress control before use.

`reset()` reconstructs that placement on its next sample. Temporal plugins must
then be replayed from the stable origin at the original cadence with identical
inputs and controls. Unclassified/nondeterministic plugins retain their catalog
limitations; a frozen clock alone does not reset plugin history. `dispose()` is
idempotent, releases the native instance and clears its last output screen.
Disposing an older output cannot clear a newer output's sample. Unloading its show
also retires that show's screen sample at the next presentation tick.
When a Picture sample retires, that tick recomposes the ordinary layers from a
blank surface, including regions without a layer.
Dispose output nodes before their inputs. Re-entry creates fresh nodes; disposed
or detached sources fail explicitly. Reset or unload the show to stop its source
workers and controllers through the normal show lifecycle.

`Picture.placement(occurrenceId,plugin,params,clock)` emits an L4 saved filter
placement. Append it in order to a clip's `effects` (clock `local` or `project`),
a track's `effects`, `master_effects.before_titles`, or
`master_effects.after_titles`. Legacy `effects` still run last. Layer source
filtering corresponds to clip filtering; filtering a mix result corresponds to
processing that composite/track; filtering the screen corresponds to the master
picture. The saved renderer applies its own transforms, titles and audio timing.
No live graph silently changes saved placement order.

`Picture.savedTransition(id,outgoing,incoming,{style,overlap,from,to,easing})`
emits the saved join record using the same catalog binding, ordered inputs and
`p1` mapping. `overlap` is rational seconds; valid trimmed handles are required.
The saved validator checks occurrence identities, domains and overlap. Saved
progress spans first through last overlap frame, including both endpoints;
a one-frame overlap cuts to B. Live functions cannot be serialized: replace them
with constants or saved keyframes. Existing `new Filter`, `add_filter` and
`set_parameter` calls are unchanged.

## Animate timed words with TextLayer

`setCaption(words, style)` lays out one caption phrase and returns
`[width, height]` in pixels. Each word has `text`, `begin`, and `end`.
Use seconds or rational times such as `{num: 6, den: 25}`. Keep the intervals
in order and disjoint. Call `captionAt(time)` with the playback position
for each frame. It returns the zero-based active word index, or `-1` in a
gap or outside the phrase. The phrase is transparent before the first
word and at or after the last word's end. Seeking backwards uses the same
layout and recomputes the highlight from the requested time.

Save this as `caption.js` and run `freej -s 360x640 -j caption.js`. For footage
in a show, add the TextLayer above the video and pass the video's playback
position to `captionAt()`.

```javascript
const caption = new TextLayer();
caption.font("sans:bold");
caption.size(42);
add_layer(caption);
caption.set_blit("SRCALPHA");
caption.start();

const words = [
    {text: "Watch", begin: 0.00, end: 0.52},
    {text: "every", begin: 0.52, end: 0.96},
    {text: "word.", begin: 0.96, end: 1.65},
];
const [w, h] = caption.setCaption(words, {
    width: 332,
    color: 0xffffffff,
    outline: 3,
    outlineColor: 0x10121aff,
    highlight: {color: 0xffe26aff, background: 0x252044f4, scale: 1.18}
});
caption.set_position(14, get_height() - h - 90);

const fps = 25;
set_fps(fps);
for (let frame = 0; frame < 60; ++frame) {
    caption.captionAt({num: frame, den: fps});
    run(0);
}
quit();
```

| To customize | Set |
| --- | --- |
| Base and completed words | Set `color`, optional `spokenColor`, and `outline` in pixels with `outlineColor`. All colors are packed `0xRRGGBBAA`. Set the layer font and size before calling `setCaption()`. |
| Placement within the caption | Set `width`, `align` (`left`, `center`, or `right`), `gap`, or `lineGap`. The layout wraps at word boundaries. Set `breakBefore: true` on a word to start a line. Use `direction: "rtl"` for right-to-left word order with a HarfBuzz-enabled SDL_ttf. Each word is shaped individually. |
| Active word | Set `highlight.color`, `background`, `padding`, `radius`, `underline`, or `underlineWidth`. Use `scale` for the peak size and `duration` for the pop in seconds. Use `scale: 1` for steady highlighting. Neighboring words keep their positions. |

To filter just the active word, add an `effect` to `highlight`. It accepts an
installed unary frei0r `plugin`, its typed `controls`, and the same `tint`,
`padding`, and `opacity` options as VectorLayer effect groups. For example,
use this behind the sharp word for a colored halo.

```javascript
effect: {
    plugin: "builtin:IIRblur", controls: {p1: 0.3},
    tint: 0x40a0ffff, padding: 18, opacity: 0.7,
}
```

Set `placement: "replace"` inside the effect options to use the filtered
ink in place of the sharp fill. The filter starts from the active glyphs
on a transparent surface and runs once per evaluated sample. The other
words and the highlight badge stay outside that input. Use
`freej edit capabilities --json` to check the plugin ID and its controls.

This workflow uses word timestamps supplied by the script. Import the
timings from your captioning workflow and pass each short phrase to
`setCaption()`. A prepared caption keeps its font and layout through
playback. To change either, prepare the phrase again.
