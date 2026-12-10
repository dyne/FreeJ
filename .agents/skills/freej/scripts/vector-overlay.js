// Run from the saved sequence directory. Use a fresh path for each revision.
const exportPath = "vector-overlay-v1.json";
const width = 320, height = 180, frameCount = 24;
const showLive = false;

function marks(frame) {
    const x = 56 + 8 * frame;
    return [
        ["clear"],
        ["save"],
        ["translate", x, 90],
        ["rotate", frame * 0.035],
        ["beginPath"],
        ["moveTo", -34, 0],
        ["bezierCurveTo", -30, -27, 24, -31, 34, 0],
        ["quadraticCurveTo", 11, 34, -34, 0],
        ["closePath"],
        ["moveTo", -11, 0],
        ["bezierCurveTo", -11, -15, 11, -15, 11, 0],
        ["quadraticCurveTo", 0, 15, -11, 0],
        ["closePath"],
        ["setFillRule", "evenodd"],
        ["color", 0xf6be5bb0],
        ["fill"],
        ["beginPath"],
        ["moveTo", -39, 3],
        ["quadraticCurveTo", 0, 48, 39, 3],
        ["setLineCap", "round"],
        ["setLineWidth", 2.5],
        ["color", 0xfff0ccff],
        ["stroke"],
        ["restore"],
    ];
}

const cue = {
    format: "freej-vector-cue", version: 1, canvas: {width, height},
    alpha: "straight-rgba8", cadence: {num: 24, den: 1}, seed: 0, layers: ["ink"],
    frames: Array.from({length: frameCount}, (_, frame) => ({
        controls: {travel: frame / (frameCount - 1)}, layers: [marks(frame)]
    }))
};

const overlay = new VectorLayer(width, height);
if (!add_layer(overlay)) throw Error("could not attach the vector overlay");
overlay.set_blit("SRCALPHA");
overlay.start();

function paint(frame) {
    overlay.draw(target => {
        for (const [command, ...args] of cue.frames[frame].layers[0]) target[command](...args);
    });
}

const sha256 = overlay.exportCue(exportPath, JSON.stringify(cue));
echo("VECTOR_CUE " + JSON.stringify({
    id: "moving-vector-ink", path: exportPath, sha256, at: {num: 0, den: 1},
    range: {start: 0, end: frameCount}, layers: [0], fit: "fit"
}));

if (showLive) {
    let frame = 0;
    const trigger = new TriggerController();
    trigger.frame = () => paint(frame++ % frameCount);
    register_controller(trigger);
} else {
    for (let frame = 0; frame < frameCount; ++frame) paint(frame);
    quit();
}
