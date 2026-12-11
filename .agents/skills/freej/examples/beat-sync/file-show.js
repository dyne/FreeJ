// Run from this directory. The fixed 25 fps playhead reads decoded file time.
const beatSource = new BeatSource("clicks.wav", 0);
const {duration} = beatSource.getBeatState();
const fps = 25;
const lamp = new GeometryLayer(48, 48);
const cursor = new GeometryLayer(24, 24);
add_layer(lamp);
add_layer(cursor);
lamp.set_position(14, 12);
lamp.start();
cursor.start();
cursor.draw(g => g.clear(0x38efd0ff));
set_clear_all();
set_fps(fps);

let flashUntil = 0;
let beatCount = 0;
const listener = beatSource.onBeat(beat => {
    flashUntil = beat.time + 0.125;
    ++beatCount;
});

for (let frame = 0; frame < Math.ceil(duration * fps); ++frame) {
    const time = frame / fps;
    const state = beatSource.advanceTo({num: frame, den: fps});
    lamp.draw(g => g.clear(time < flashUntil ? 0xf55c71ff : 0x31131bff));
    cursor.set_position(26 + Math.round(100 * (state.phase ?? 0)), 78);
    run(0);
}
beatSource.advanceTo(duration);
beatSource.unsubscribe(listener);
echo(`Played ${duration.toFixed(1)} seconds of file time and received ${beatCount} beats.`);
quit();
