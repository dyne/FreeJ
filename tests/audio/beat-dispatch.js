// The frame pump is the only scheduler. Encode the beat count into a pixel
// so the observer can associate the submitted SDL surface with its input.
const fps = Number(read_file("cadence"));
set_fps(fps);
set_clear_all();
const layer = new GeometryLayer(48, 40);
add_layer(layer);
layer.start();
const audio = new AudioJack("replay_pcm:pulse", 2048, 48000);
const source = new BeatSource(audio);
let batch = 0, selfCalls = 0, removedCalls = 0, blocked = false;
let consistent = true;
const first = [], second = [];
const self = source.onBeat(() => {
    selfCalls++;
    source.unsubscribe(self);
    source.unsubscribe(removed);
    source.dispatch();
    throw Error("intentional live callback exception");
});
const removed = source.onBeat(() => removedCalls++);
source.onBeat(event => {
    consistent = consistent && source.getBeatState() === event;
    first.push([event.beatCount, event.frame, event.dispatchTime, batch, event.generation,
                event.droppedEvents, event.droppedInputFrames]);
    layer.draw(g => g.clear(((event.beatCount % 128) << 24) | 0x003366ff));
});
source.onBeat(event => second.push(event.beatCount));
const start = Date.now();
while (Date.now() - start < 10000) {
    if (!blocked && first.length >= 5) {
        file_to_strings("hold-frame");
        blocked = true;
    }
    batch++;
    run(0);
}
let disconnect = null;
if (fps === 40) {
    const before = first.length, old = source.getBeatState();
    // The test runner unlinks the real input while the owner waits here.
    file_to_strings("unlink");
    const limit = Date.now() + 2000;
    let detached;
    do { detached = source.getBeatState(); }
    while (detached.status !== "disconnected" && Date.now() < limit);
    run(0);
    source.dispatch();
    disconnect = {pending: detached.beatCount - old.beatCount, before, after: first.length,
                  generation: old.generation, newGeneration: detached.generation, status: detached.status};
}
echo("dispatch-proof " + JSON.stringify({fps, first, second, selfCalls, removedCalls,
                                         consistent, blocked, batch, disconnect}));
quit();
