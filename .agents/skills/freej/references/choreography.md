# Choreograph motion in FreeJ

Name what the viewer should notice and how the moment should feel. Give the
most important element the clearest movement. Let light supporting motion
follow it and hold the final pose long enough to read. Set the resting type,
color and safe margins with the [design guide](design.md) before animating.

## Plan the beats

| Intent | Direction in FreeJ |
|---|---|
| Guide attention | Let the title, subject or shape arrive first. Delay a smaller accent by a few frames. Keep the shot steady while the viewer reads. |
| Give a reveal weight | Establish the composition, reveal the main shape, then let its stroke, reflection or accent settle. Reserve overshoot for a small accent when the piece calls for a playful feel. |
| Move with a clear character | Use a short direct path for emphasis, a gentle arc for a softer reveal, or a long smooth move for a deliberate change. Reuse an easing family and a few durations across related cues. |
| Change scenes | Use a common direction or focal point for the departing and arriving elements. Accelerate the departure and decelerate the arrival. Preserve a clear reading order when the two overlap. |
| Add depth or rhythm | Give the foreground the strongest movement and the background a smaller drift or counter-move. Keep optional ambient motion quiet around text. Use a [frequency band](layers.md#follow-live-sound) or an onset to nudge a supporting accent when sound drives the scene. |

Set durations in frames at the delivery cadence. Match travel to the
distance and the size of the viewport. Keep a reduced-motion version with
stationary fades and a static alternative to loops. Review each format at
show speed, then step through the first visible frame, the settle, and the
exit. For a loop, watch across the seam. For a constant-speed pen reveal,
use [a measured path](drawing.md#reveal-a-stroke-by-distance).

## Stage a lower third

The title rises a short distance and eases to rest. A warm underline follows
three frames later, and both leave together. The photograph stays still.
At 25 fps the entrance takes eight frames, the exit starts at frame 48, and
the cue clears at frame 54. Set `reducedMotion` to `true` for stationary
fades with the same timing.

Save this as `lower-third.js`. Run from the release's `examples/layouts`
directory, which contains `motion.js`, the photograph and the font. Use
`freej -s 640x360 -j /absolute/path/lower-third.js`. Repeat at `360x640`.
The show uses the installed layout helper for the timing and a VectorLayer
for the accent.

```javascript
include("motion.js");

const reducedMotion = false;
const fps = 25;
const enterFrames = 8;
const exitAt = 48;
const lastFrame = 54;
const view = {width: get_width(), height: get_height()};
const factor = Math.min(view.width, view.height) / 360;
const px = value => Math.max(1, Math.round(value * factor));
const margin = px(24);
const {caption: titleBox} = measure_layout({...view, root: {
    id: "stage", children: [{
        id: "caption", width: Math.min(px(304), view.width - 2 * margin),
        height: px(76), overlay: {anchor: "bottom-left", x: margin, y: -margin}
    }]
}}).boxes;
const accentBox = {
    x: titleBox.x + px(16), y: titleBox.y + titleBox.height - px(3),
    width: px(62), height: px(3)
};

function attach(layer) {
    if (!add_layer(layer)) throw new Error("Could not attach layer");
    layer.start();
}

const photo = new ImageLayer("freej-at-piksel2005.jpg");
attach(photo);
photo.place({x: 0, y: 0, ...view}, "cover");

const title = new ImageLayer();
title.layout({
    width: Math.round(titleBox.width), height: Math.round(titleBox.height),
    font: "DejaVuSans.ttf",
    root: {id: "panel", background: "#16242BF5", padding: px(16), gap: px(3),
        vertical: "center", children: [
            {id: "place", text: "Piksel 2005", size: px(12), foreground: "#F4B55CFF"},
            {id: "headline", text: "Making pictures live", size: px(24), foreground: "#F6F1E8FF"}
        ]}
});
attach(title);

const accent = new VectorLayer(accentBox.width, accentBox.height);
accent.set_color(244, 181, 92, 255);
accent.fillRect(0, 0, accentBox.width, accentBox.height);
attach(accent);

function cue(rest, at) {
    const sample = layoutTransition(view, rest, {
        at, enter: {frames: enterFrames, fade: true},
        hold: exitAt - at - enterFrames,
        exit: {frames: lastFrame - exitAt, fade: true}
    });
    return frame => {
        const box = sample(frame);
        const lift = reducedMotion ? 0 : px(12) * (1 - box.opacity);
        return {...box, y: box.y + lift};
    };
}
const titleAt = cue(titleBox, 0);
const accentAt = cue(accentBox, 3);

set_clear_all();
set_fps(fps);
for (let frame = 0; frame <= lastFrame; ++frame) {
    title.place(titleAt(frame));
    accent.place(accentAt(frame));
    run();
}
echo("Lower third complete");
quit();
```

For a headless check on SDL3, set `SDL_VIDEO_DRIVER=dummy` and add
`-c -D 1`. Look for `Lower third complete` and status 1 from startup
`quit()`. Check that the title is legible as it settles and that the
underline leads the eye back to the text. If the entrance competes with the
shot, shorten the travel. If the exit feels abrupt, extend the departure
without changing the readable hold.

## Bake the cue into a saved edit

Deliver YAML motion as a standard FreeJ sequence that opens with
`freej edit play`. For a path drawing on with a marker at its tip, use
the [inline reveal](edit-cli.md#animate-a-path-in-yaml) and set its timing in
the sequence. For clip motion, use native sequence controls and keyframes.

For a video clip carrying the overlay, [place it in a named layout](design.md#adapt-a-saved-sequence-to-a-named-box)
at the resting bounds. Bake the sampled position offset and opacity into
`transform.controls`. Use the same cadence in the sequence. If the motion
comes from an existing show, run this authoring helper before `quit()`
to print the title's controls as data for the sequence.

```javascript
function bakeClipControls(sample, rest, startFrame = 0) {
    const y = [];
    const opacity = [];
    for (let frame = 0; frame <= lastFrame; ++frame) {
        const box = sample(frame);
        const at = {num: startFrame + frame, den: fps};
        y.push({at, value: box.y - rest.y});
        opacity.push({at, value: box.opacity});
    }
    return {
        y: {value: y[0].value, interpolation: "linear", keys: y},
        opacity: {value: opacity[0].value, interpolation: "linear", keys: opacity}
    };
}
echo(JSON.stringify(bakeClipControls(titleAt, titleBox)));
```

The keys use project time. If the cue starts later, pass that project frame
as `startFrame`. Bake the accent separately with `accentAt` and `accentBox`
if it is an independent clip. Sampling every cue frame retains the live
easing at the authored cadence. Use zero clip fades when the keys supply
the complete opacity envelope.

Saved clip controls animate a video asset. To deliver a drawn overlay as a
native cue, follow the [cue export and replay contract](drawing.md#place-a-cue-over-footage)
for the installed build. Run `freej edit validate PROJECT`, inspect the
key values with `freej edit explain PROJECT --frame N`, then play the
sequence at the target layout and cadence.

Motion direction adapted from LottieFiles' MIT-licensed *Motion Design Skill*.
