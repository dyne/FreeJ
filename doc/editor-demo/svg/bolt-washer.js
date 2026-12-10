// Run with bolt-washer.svg in the working directory.
const width = 320;
const height = 192;
const art = new SVGLayer(width, height);
if (!art.open("bolt-washer.svg")) throw Error("Could not open bolt-washer.svg");

const bolt = art.byId("bolt");
const rest = bolt.authoredMatrix();
const shank = art.query("#bolt > .shank");
const washer = art.byId("washer");
const square = art.byId("square");
const bounds = washer.bounds("global");
const center = { x: bounds.x + bounds.width / 2, y: bounds.y + bounds.height / 2 };
if (!shank || shank.id !== null || shank.parent !== bolt ||
    art.hitTest(center.x, center.y) !== washer || art.hitTestPixels(96, 96) !== washer) {
    throw Error("Expected the anonymous shank and a bounding-box hit on the washer");
}

const snapshot = washer.renderElement(32, 32);
const holeAlpha = snapshot.pixels[16 * snapshot.stride + 16 * 4 + 3];
const rimAlpha = snapshot.pixels[16 * snapshot.stride + 28 * 4 + 3];
if (holeAlpha !== 0 || rimAlpha !== 255) throw Error("Expected a transparent hole and opaque rim");

const background = new GeometryLayer(width, height);
background.color(20, 29, 42, 255);
background.rectangle_fill(0, 0, width, height);
if (!add_layer(background) || !add_layer(art)) throw Error("Could not attach the layers");
art.set_blit("SRCALPHA");
background.start();
art.start();
set_clear_all();
const fps = 24;
set_fps(fps);

for (let frame = 0; frame < 2 * fps; frame++) {
    const seconds = frame / fps;
    const rotation = SVGLayer.rotationMatrix(180 * seconds);
    const { a, b, c, d, e, f } = SVGLayer.multiplyMatrices(rest, rotation);
    bolt.setMatrix(a, b, c, d, e, f);
    shank.resetToAuthoredTransform();
    shank.rotate(12 * Math.sin(seconds * 2 * Math.PI), 10, 0);
    if (frame === fps) square.setFill("#f2776b");
    run();
}

echo("Bolt and washer: named group, anonymous child, bounds, picking and transparent hole verified");
quit();
