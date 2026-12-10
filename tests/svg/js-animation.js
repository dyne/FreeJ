function check(value, message) {
    if (!value) throw Error(message);
}

function throws(callback, pattern) {
    try {
        callback();
    } catch (error) {
        check(pattern.test(String(error)), String(error));
        return;
    }
    throw Error("expected exception matching " + pattern);
}

const coefficients = ["a", "b", "c", "d", "e", "f"];
const values = matrix => coefficients.map(coefficient => matrix[coefficient]);
const near = (a, b) => Math.abs(a - b) < 1e-4;
const matrixIs = (matrix, expected) => values(matrix).every((value, i) => near(value, expected[i]));
const samePixels = (a, b) => a.length === b.length && a.every((byte, i) => byte === b[i]);
const pixel = (snapshot, x, y) => Array.from(
    snapshot.pixels.subarray(y * snapshot.stride + x * 4, y * snapshot.stride + x * 4 + 4)
).join(",");
const transparent = "0,0,0,0";
const box = ({x, y, width, height}) => [x, y, width, height].join(",");

const empty = new SVGLayer(120, 120);
check(empty.hitTest(0, 0) === null && empty.hitTestPixels(0, 0) === null &&
      empty.viewportPoint(0, 0) === null, "empty document inspection");
throws(() => empty.applyStyleSheet("path { fill: red }"), /load artwork/);

const svg = new LunaSvgLayer(120, 120);
check(svg.open("renderer-contract.svg"), "load edited fixture");
const bolt = svg.byId("bolt");
const washer = svg.byId("washer");
const palette = svg.byId("palette");
const top = svg.byId("alphaTop");
const label = svg.byId("label").children[0];
const [first, second] = svg.queryAll(".sibling");

check(washer.hasAttribute("d") && !washer.hasAttribute("width") &&
      washer.getAttribute("width") === null && washer.getAttribute("fill-rule") === "evenodd" &&
      washer.supportsAttribute("d") && !washer.supportsAttribute("width") &&
      !washer.supportsAttribute("id") && !label.supportsAttribute("fill"), "attribute reading and edit support");
check(box(washer.bounds()) === "0,0,12,12" && box(washer.bounds("parent")) === "1,1,12,12" &&
      box(washer.bounds("global")) === "22,16,24,24" && label.bounds() === null, "three bounds spaces");
check(matrixIs(washer.localMatrix(), [1, 0, 0, 1, 1, 1]) &&
      matrixIs(washer.authoredMatrix(), [1, 0, 0, 1, 1, 1]) &&
      matrixIs(washer.parentMatrix(), [1, 0, 0, 1, 1, 1]) &&
      matrixIs(washer.globalMatrix(), [2, 0, 0, 2, 22, 16]) && label.localMatrix() === null,
      "nested matrix spaces");
const stamp = svg.byId("stamp");
check(matrixIs(stamp.localMatrix(), [1, 0, 0, 1, 0, 0]) &&
      matrixIs(stamp.parentMatrix(), [1, 0, 0, 1, 10, 32]), "use placement in parent space");
check(svg.hitTest(34, 28) === washer && svg.hitTest(17, 14) === null &&
      svg.hitTest(124, 22) === top && svg.hitTest(22, 66) === stamp,
      "viewport picks hole bounds, topmost overlap and authored use");
const mapped = svg.viewportPoint(17, 44);
check(mapped.x === 34 && mapped.y === 28 && svg.hitTestPixels(17, 44) === washer &&
      svg.viewportPoint(17, 29) === null && svg.hitTestPixels(17, 29) === null,
      "viewBox and contain letterbox conversion");
throws(() => svg.hitTest(NaN, 0), /finite/);
throws(() => washer.bounds("layer"), /bounds space/);

const isolated = washer.renderElement(24, 12, "stretch");
check(isolated.width === 24 && isolated.height === 12 && isolated.stride === 96 &&
      isolated.alpha === "straight" && isolated.pixels instanceof Uint8Array &&
      isolated.pixels.length === 24 * 12 * 4 && pixel(isolated, 2, 1) === "32,64,96,255" &&
      pixel(isolated, 12, 6) === transparent, "independent RGBA snapshot and retained hole");
const contained = washer.renderElement(24, 12);
check(pixel(contained, 2, 1) === transparent && pixel(contained, 6, 1) === "32,64,96,255",
      "element snapshot contains within target");
isolated.pixels[4 * 26] = 0;
check(pixel(washer.renderElement(24, 12, "stretch"), 2, 1) === "32,64,96,255",
      "snapshot bytes are detached from artwork");
throws(() => washer.renderElement(2.5, 12), /dimensions/);
throws(() => washer.renderElement(12, 12, "cover"), /snapshot fit/);
throws(() => label.renderElement(12, 12), /could not render/);

const relativeRest = values(bolt.localMatrix());
const expected = [1, 0, 0, 1, 4, 3];
check(expected.every((value, i) => value === relativeRest[i]), "save original group transform");
const matrix = (a, b, c, d, e, f) => ({a, b, c, d, e, f});
const multiply = SVGLayer.multiplyMatrices;
const pivot = LunaSvgLayer.rotationMatrix(90, 2, 3);
check(matrixIs(pivot, [0, 1, -1, 0, 5, 1]), "local pivot rotation helper");
check(matrixIs(SVGLayer.rotationMatrix(90), [0, 1, -1, 0, 0, 0]), "rotation defaults to origin");
check(matrixIs(multiply(pivot, SVGLayer.invertMatrix(pivot)), [1, 0, 0, 1, 0, 0]),
      "invert nonsingular affine matrix");
check(LunaSvgLayer.invertMatrix(matrix(1, 2, 2, 4, 5, 6)) === null, "singular affine inverse");
const expectedRelative = [
    pivot, matrix(2, 0, 0, 3, 0, 0), matrix(1, 0.25, 0.5, 1, 0, 0), matrix(1, 0, 0, 1, 1, 2)
].reduce((left, right) => multiply(left, right), bolt.localMatrix());
check(bolt.rotate(90, 2, 3) && bolt.scale(2, 3) && bolt.shear(0.5, 0.25) && bolt.translate(1, 2) &&
      matrixIs(bolt.localMatrix(), values(expectedRelative)) &&
      matrixIs(bolt.authoredMatrix(), expected) && bolt.resetToAuthoredTransform() &&
      matrixIs(bolt.localMatrix(), expected), "relative operations post-multiply and reset retains authored pose");
throws(() => bolt.setMatrix(1, 0, 0, 1, 1e100, 0), /coordinate range/);
throws(() => bolt.setMatrix(1, 0, 0), /six/);
throws(() => bolt.rotate(90, 2), /pivot/);
throws(() => label.translate(1, 1), /unsupported/);
throws(() => bolt.setMatrix.call(svg, 1, 0, 0, 1, 0, 0), /SVG node/);

const palettePixel = () => pixel(palette.renderElement(12, 8), 5, 4);
check(svg.applyStyleSheet(".swatch { fill: red }") && palettePixel() === "32,64,96,255",
      "ordinary stylesheet leaves authored inline fill");
check(svg.applyStyleSheet("#palette { fill: #3355dd !important }") && palettePixel() === "51,85,221,255",
      "important declaration overrides authored inline fill");
throws(() => svg.applyStyleSheet(".swatch { fill: lime } #washer { id: moved }"), /supported CSS/);
throws(() => palette.setAttributes({fill: "lime", width: -1}), /invalid value/);
throws(() => palette.setAttributes(["lime"]), /plain SVG attribute map/);
throws(() => palette.setAttributes({get fill() { throw Error("map getter executed"); }}), /data properties/);
throws(() => washer.setAttribute("id", "renamed"), /unsupported/);
check(palettePixel() === "51,85,221,255" && svg.byId("washer") === washer,
      "rejected map and stylesheet leave artwork unchanged");
check(palette.setAttributes({fill: "#bb3300", width: 5}) && palette.getAttribute("width") === "5" &&
      palette.bounds().width === 5 && palettePixel() === "187,51,0,255",
      "direct paint edit overrides stylesheet and updates rect geometry");
check(first.setFill("#8844cc") && pixel(first.renderElement(8, 8), 4, 4) === "136,68,204,255" &&
      pixel(second.renderElement(8, 8), 4, 4) === "32,224,32,255", "independent anonymous path paint");
check(washer.setAttribute("d", "M0 0H12V8H0Z M2 2H10V6H2Z") && washer.bounds().height === 8 &&
      washer.getAttribute("fill-rule") === "evenodd" &&
      pixel(washer.renderElement(24, 16), 12, 8) === transparent, "changed contours keep their winding rule");
check(first.setStroke("gold") && first.setStrokeWidth(1) && first.getAttribute("stroke") === "gold" &&
      first.getAttribute("stroke-width") === "1", "stroke helpers");
check(top.setOpacity(0.5), "opacity edit");
const translucent = pixel(top.renderElement(12, 12), 6, 6).split(",").map(Number);
check(translucent.slice(0, 3).join(",") === "0,0,255" && [127, 128].includes(translucent[3]),
      "straight-alpha color and authored opacity");
check(top.setVisible(false) && pixel(top.renderElement(12, 12), 6, 6) === transparent &&
      top.setVisible(true) && pixel(top.renderElement(12, 12), 6, 6).split(",")[2] === "255" &&
      top.setVisible(false), "hide and restore visibility");
throws(() => top.setVisible(0), /boolean/);
throws(() => top.setOpacity(1.1), /out-of-range/);
throws(() => top.setOpacity(1 + Number.EPSILON), /out-of-range/);
throws(() => first.setStrokeWidth(-1), /out-of-range/);
check(label.data === "K", "authored text value");
label.data = "WWW";
check(label.data === "WWW" && label.parent.children[0] === label, "edit retained text data");
throws(() => { label.data = 5; }, /string/);

const groupRest = bolt.authoredMatrix();
const childRest = washer.authoredMatrix();
const baseline = bolt.renderElement(60, 40, "stretch").pixels;
const replay = [];
var elapsedSeconds = 0;
const controller = new TriggerController();
controller.frame = function () {
    const t = elapsedSeconds;
    const group = multiply(groupRest, matrix(1, 0, 0, 1, 0, 5 * t));
    const child = multiply(childRest, SVGLayer.rotationMatrix(t * 45, 6, 4));
    bolt.setMatrix(...values(group));
    washer.setMatrix(...values(child));
    replay.push({
        time: t,
        group: values(bolt.globalMatrix()),
        child: values(washer.localMatrix()),
        pixels: bolt.renderElement(60, 40, "stretch").pixels
    });
    return true;
};
check(register_controller(controller), "register native frame callback");

function verifyReplay() {
    check(replay.map(frame => frame.time).join(",") === "0,1,2,2,1,0", "engine dispatched all fixed times");
    for (const [i, frame] of replay.entries()) {
        const mirrored = replay[replay.length - i - 1];
        const t = frame.time;
        check(near(frame.group[5], 14 + 10 * t) && near(frame.child[0], Math.cos(t * Math.PI / 4)) &&
              near(frame.child[1], Math.sin(t * Math.PI / 4)), "translated group and rotated child");
        check(samePixels(frame.pixels, mirrored.pixels), "same frame bytes in reverse playback");
    }
    check(samePixels(replay[0].pixels, baseline) && !samePixels(replay[0].pixels, replay[1].pixels) &&
          !samePixels(replay[1].pixels, replay[2].pixels), "fixed times cause observable pixel changes");
    bolt.translate(8, 6);
    washer.rotate(90);
    check(bolt.resetToAuthoredTransform() && washer.resetToAuthoredTransform() &&
          matrixIs(bolt.localMatrix(), values(groupRest)) && matrixIs(washer.localMatrix(), values(childRest)) &&
          samePixels(bolt.renderElement(60, 40, "stretch").pixels, baseline),
          "reset restores the original pose and pixels");
    svg.close();
    throws(() => washer.setFill("red"), /stale/);
    throws(() => washer.renderElement(12, 12), /stale/);
}
