// Run after liquid-emblem-live.js with LIQUID_EMBLEM_REPLAY defined.
const width = 160, height = 120;
const layer = new VectorLayer(width, height);
const paint = liquidEmblem(width, height);
const filters = [new Filter("Invert0r"), new Filter("Invert0r")];
if (!add_layer(layer)) throw Error("attach the emblem layer");
layer.start();

function expectedFrame(time) {
    layer.draw(g => paint(g, time));
    const {pixels} = layer.rgba("straight");
    return Uint32Array.from({length: width * height}, (_, i) =>
        (pixels[i * 4 + 3] << 24) | (pixels[i * 4] << 16) |
        (pixels[i * 4 + 1] << 8) | pixels[i * 4 + 2]);
}

function waitForFrame(expected, passes) {
    const mask = passes % 2 ? 0x00ffffff : 0;
    const deadline = Date.now() + 3000;
    while (Date.now() < deadline) {
        try {
            const {pixels} = picture_sample(layer, 0);
            if (pixels.length === expected.length &&
                pixels.every((pixel, i) => (pixel >>> 0) === ((expected[i] ^ mask) >>> 0))) return;
        } catch (e) {
            if (!String(e).includes("no published frame")) throw e;
        }
        run(0);
    }
    throw Error("emblem pixels did not settle with " + passes + " attached filters");
}

const first = expectedFrame(1.7);
waitForFrame(first, 0);
layer.add_filter(filters[0]);
waitForFrame(first, 1);
layer.add_filter(filters[1]);
waitForFrame(first, 2);

const second = expectedFrame(4.5);
if (!second.some((pixel, i) => pixel !== first[i])) throw Error("emblem did not morph");
waitForFrame(second, 2);
layer.rem_filter(filters[0]);
waitForFrame(second, 1);
layer.rem_filter(filters[1]);
waitForFrame(second, 0);

const third = expectedFrame(7.5);
if (!third.some((pixel, i) => pixel !== second[i])) throw Error("third contour did not change");
waitForFrame(third, 0);
const repeat = expectedFrame(10.7);
if (!repeat.every((pixel, i) => pixel === first[i])) throw Error("loop did not repeat");
waitForFrame(repeat, 0);
echo("PASS liquid emblem morph, loop and filter attachment/removal");
quit();
