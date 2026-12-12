// Run in this installed directory: freej -s 128x96 -j show.js
var blenderShow = null;
function openBlenderShow() {
    if (typeof BlenderLayer !== 'function') {
        echo('BlenderLayer unavailable: use a Linux compatibility build with FREEJ_WITH_BLENDER=ON and host EGL.');
        quit(); return null;
    }
    const silent = typeof BLENDER_SHOW_SILENT !== 'undefined' && BLENDER_SHOW_SILENT;
    const screen = new Screen();
    const movie = new Layer('moving.mkv');
    const scene = new BlenderLayer(get_width(), get_height());
    scene.open('scene.glb');
    const accent = scene.parts().find(part => part.name === 'AccentLeft').id;
    scene.selectClip(scene.clips()[0].id); scene.setLoop(true);
    // The original GLB has no cameras: null selects rest-bounds framing.
    scene.selectCamera(scene.cameras().length ? scene.cameras()[0].id : null);
    add_layer(movie); add_layer(scene); scene.set_blit('SRCALPHA');
    movie.start(); scene.start(); scene.pause();
    set_clear_all(); set_fps(25);
    const beats = new BeatSource('clicks.wav', 0);
    let flashUntil = -1, beatCount = 0;
    const listener = beats.onBeat(beat => { flashUntil = beat.time + .125; ++beatCount; });
    function advance(seconds) {
        beats.advanceTo(seconds);
        const scale = seconds < flashUntil ? 1.4 : 1;
        scene.setPart(accent, {scale:[scale, scale, scale]});
        scene.sample(seconds); // synchronous native publication; seconds and loops are native
        return {seconds, scale, beatCount, published:scene.frameSeconds};
    }
    function snapshot(seconds) {
        // Stop only the movie producer while copying all three frame sources.
        // This avoids mixing two decoder frames in a capture; its state survives.
        movie.stop(); movie.activate();
        try {
            const state = advance(seconds);
            return {state, frame:picture_sample(screen, seconds),
                scene:picture_sample(scene, seconds), video:picture_sample(movie, seconds)};
        } finally { movie.start(); }
    }
    if (!silent) {
        const trigger = new TriggerController(); let frame = 0;
        trigger.frame = () => { advance(frame++ / 25); return true; };
        register_controller(trigger);
        echo('Blender parts: ' + JSON.stringify(scene.parts()));
        echo('Blender clips: ' + JSON.stringify(scene.clips()));
        echo('Playing moving footage; file clicks pulse AccentLeft. Esc closes.');
    }
    const keys = new KeyboardController();
    keys.pressed_esc = () => { scene.close(); movie.stop(); quit(); };
    register_controller(keys);
    return {scene, movie, screen, accent, advance, snapshot,
        close() { beats.unsubscribe(listener); scene.close(); movie.stop(); }};
}
blenderShow = openBlenderShow();
