// A small animated panel with a Promise checkpoint after the show evaluation.
const show = { viewport: { width: 80, height: 60 }, fps: 24 };
const { width, height } = show.viewport;
const layer = new GeometryLayer(width, height);
layer.color(90, 215, 170, 255);
layer.rectangle_fill(20, 18, 60, 42);
if (!add_layer(layer)) {
    throw new Error("could not attach the show layer");
}
layer.start();
set_clear_all();
set_fps(show?.fps ?? 24);

const frameCount = 24;
for (let frame = 0; frame < frameCount; ++frame) {
    layer.set_position(frame % 12, 0);
    run();
}

Promise.resolve(frameCount).then(frames => {
    echo(`Modern show rendered ${frames} frames`);
    quit();
});
