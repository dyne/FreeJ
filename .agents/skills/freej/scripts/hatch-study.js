// A ballpoint study for the classic FreeJ host. See references/drawing.md.
const seed = 1207;
const spacing = 4;
const lastFrame = 47;
const paperFrames = 4;
const revealFrames = 32;

if (!Number.isInteger(spacing) || spacing < 1 ||
    !Number.isInteger(lastFrame) || lastFrame < 0) {
    throw new Error("Use positive integer spacing and a nonnegative integer lastFrame");
}

const width = get_width(), height = get_height();
const scale = Math.min(width, height) / 180;
const x = value => Math.round(width / 2 + value * scale);
const y = value => Math.round(height / 2 + value * scale);
const paper = new GeometryLayer(width, height);
const ink = new GeometryLayer(width, height);
for (const layer of [paper, ink]) {
    if (!add_layer(layer)) throw new Error("Could not attach drawing layer");
    layer.start();
}
paper.color(242, 232, 212, 255);
paper.clear();
ink.set_blit("SRCALPHA");
ink.color(0, 0, 0, 0);
ink.clear();
ink.color(32, 48, 70, 255);

// Keep the same variation on a row when a new spacing leaves that row in.
const strokes = [];
let state = seed >>> 0;
for (let row = -38; row <= 38; ++row) {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    if ((row + 38) % spacing !== 0) continue;
    const span = 57 * Math.sqrt(1 - (row / 42) ** 2);
    const tilt = span / 3;
    const wobble = (state >>> 29) - 3;
    strokes.push([-span, row + tilt, span + wobble, row - tilt + wobble]);
}

set_clear_all();
set_fps(24);
let drawn = 0;
for (let frame = 0; frame <= lastFrame; ++frame) {
    const progress = Math.min(1, Math.max(0, frame - paperFrames) / revealFrames);
    const count = Math.floor(strokes.length * progress);
    while (drawn < count) {
        const [x1, y1, x2, y2] = strokes[drawn++];
        ink.line(x(x1), y(y1), x(x2), y(y2));
    }
    run();
}
echo(`Hatch study rendered ${lastFrame + 1} frames`);
quit();
