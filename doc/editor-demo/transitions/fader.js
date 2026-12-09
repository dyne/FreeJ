// Run beside the PNG cards. In Git this is doc/editor-demo/transitions.
// In the release archive this is examples/transitions.
// Commands are in doc/editing-guide.md in Git and examples/editing-guide.md in the archive.
include("../lib/picture.js");
var output = new Screen();
function source(path) {
    var layer = new ImageLayer(); layer.open(path); output.add_layer(layer);
    var deadline = Date.now() + 3000;
    for (;;) {
        try { picture_sample(layer, 0); return layer; }
        catch (e) { if (String(e).indexOf("no published frame") < 0 || Date.now() >= deadline) throw e; }
        run(0);
    }
}
var A = source("A.png"), B = source("B.png"), fader = 0;
var join = Picture.transition(A, B, {style:"wipe-left", progress:function () { return fader; }});
// Set fader in a MIDI, OSC or keyboard callback to hold or reverse the wipe.
// To invert only A: var treatedA = Picture.filter(A,"builtin:invert0r",{});
// then pass treatedA instead of A. To invert the finished output, filter join.
var frames = 0, trigger = new TriggerController();
trigger.frame = function () {
    fader = Math.min(frames, 24) / 24;
    join.render(output, {frame:frames++,cadence:{num:25,den:1}});
    if (frames === 25) {
        echo("FADER_COMPLETE:25 frames A=0 B=1");
        rem_controller(trigger); join.dispose(); quit();
    }
};
set_fps(25); register_controller(trigger);
while (frames < 25) run(0);
