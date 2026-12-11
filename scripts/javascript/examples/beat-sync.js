// Live PipeWire show. See beat-sync.md for source selection and launch.
function playLiveBeat() {
    const port = read_file("beat-sync-port.txt")?.trim();
    if (!port || !port.includes(":") || /[\r\n]/.test(port)) {
        echo("Choose one output from pw-link -o and save its node:port in beat-sync-port.txt.");
        quit();
        return;
    }

    const width = get_width();
    const height = get_height();
    const lamp = new GeometryLayer(Math.floor(width / 2), Math.floor(height / 2));
    const cursor = new GeometryLayer(Math.max(2, Math.floor(width / 20)),
                                     Math.max(2, Math.floor(height / 15)));
    const left = Math.floor(width / 10);
    const travel = Math.floor(width * 0.7);
    const row = Math.floor(height * 0.75);
    const warmingColor = 0xb57520ff;
    const disconnectedColor = 0x3c4658ff;
    const beatColors = [0x356bb0ff, 0xf55c71ff];

    add_layer(lamp);
    add_layer(cursor);
    lamp.start();
    cursor.start();
    cursor.draw(g => g.clear(0x38efd0ff));
    set_clear_all();

    const source = new BeatSource(new AudioJack(port, 2048, 48000));
    echo(`Listening to ${port}; waiting for a steady beat.`);
    source.onBeat(beat => {
        lamp.draw(g => g.clear(beatColors[beat.beatCount % 2]));
        echo(`Beat ${beat.beatCount}: ${beat.bpm.toFixed(1)} BPM at capture frame ${beat.frame}`);
    });

    let status;
    const trigger = new TriggerController();
    trigger.frame = () => {
        const state = source.getBeatState();
        if (state.status !== status) {
            status = state.status;
            if (status === "warming") {
                lamp.draw(g => g.clear(warmingColor));
                echo("Acquiring tempo; keep the rhythm going.");
            } else if (status === "disconnected") {
                lamp.draw(g => g.clear(disconnectedColor));
                echo("Input disconnected; check the selected PipeWire output.");
            }
        }
        cursor.set_position(left + Math.round((state.phase ?? 0) * travel), row);
    };
    register_controller(trigger);
}

playLiveBeat();
