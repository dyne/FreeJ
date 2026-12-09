"""Shared path sampling, trim seams, and script-side motion authoring."""
import json
from pathlib import Path
import sys
import tempfile

sys.dont_write_bytecode = True
from test_vector_cues import PLATE, at, sample


def exercise(driver, helper, root):
    image = sample(driver, root, "vector-motion", f"include({json.dumps(str(helper))});\n" + """
const path = overlay.path().moveTo(2, 3).lineTo(17, 3).lineTo(17, 8);
function close(a,b) { return Math.abs(a-b) < 1e-8; }
function point(p,x,y) {
    if (!p || !close(p[0],x) || !close(p[1],y)) throw Error("point/tangent " + p);
}
if (!close(path.length(),20)) throw Error("measured length");
point(path.pointAtDistance(18), 17, 6);
point(path.tangentAtDistance(15), 1, 0);
point(path.tangentAt(0.9), 0, 1);
point(path.pointAtDistance(-100), 2, 3);
if (overlay.path().moveTo(0,0).tangentAt(0) !== null) throw Error("zero-length tangent");
const clip = path.trim(0.2, 0.7);
point(clip.pointAt(0), 6, 3);
point(clip.pointAt(1), 16, 3);
if (!close(clip.length(),10) || !close(path.length(),20)) throw Error("trim must return new path");
const wrap = path.trim(0, 0.5, 0.75);
point(wrap.pointAt(0),17,3);
point(wrap.pointAt(1),7,3);
if (!close(wrap.length(),10) || path.trim(0.5,0.5).length() !== 0 ||
    path.trim(0,1,0.5).length() !== 20) throw Error("wrap and zero/full span");

const square = overlay.path().moveTo(40,40).lineTo(60,40).lineTo(60,60).lineTo(40,60).closePath();
const seam = square.trim(0,0.5,-0.25);
point(seam.pointAt(0),40,60);
point(seam.pointAt(1),60,40);
if (!close(seam.length(),40)) throw Error("closed seam");
const gapped = overlay.path().moveTo(15,80).lineTo(35,80).moveTo(65,80).lineTo(85,80);
const partial = gapped.trim(0.25,0.75);
point(partial.pointAt(0),25,80);
point(partial.pointAt(1),75,80);

const phase = VectorMotion.time(0.75, {index: 1, stagger: 0.25, rate: 3, mode: "pingpong"});
if (phase !== 0.5 || VectorMotion.ease(phase) !== 0.5 ||
    VectorMotion.time(2.5,{mode:"repeat"}) !== 0.5) throw Error("stagger and remap");
if (VectorMotion.spring(0) !== 0 ||
    !(VectorMotion.spring(0.2, 2.5, 0.1) > 1) ||
    !close(VectorMotion.spring(10, 2.5, 1), 1) ||
    !close(VectorMotion.spring(10, 2.5, 2), 1)) throw Error("damped spring");
const a = [["moveTo",100,80],["quadraticCurveTo",110,90,120,80],["lineTo",110,70],["closePath"]];
const b = [["moveTo",100,90],["quadraticCurveTo",110,100,120,90],["lineTo",110,75],["closePath"]];
const morph = VectorMotion.morph(a,b,phase);
point(morph[0].slice(1),100,85);
point(morph[1].slice(1,3),110,95);
try {
    VectorMotion.morph(a,[...b.slice(0,3),["lineTo",99,0]],0.5);
    throw "accepted missing contour correspondence";
} catch (e) { if (!(e instanceof Error)) throw e; }

const repeat = VectorMotion.repeat([["fillRect",180,20,8,8]],3,VectorMotion.pivot(180,20,{dx:20}));
const pivot = VectorMotion.pivot(180,20,{angle:Math.PI / 2});
point([pivot[0]*190+pivot[2]*20+pivot[4], pivot[1]*190+pivot[3]*20+pivot[5]],180,30);

overlay.draw(g => {
    g.clear();
    g.color(0xffffffff);
    g.stroke(seam);
    g.stroke(partial);
    g.beginPath();
    for (const [command,...args] of morph) g[command](...args);
    g.fill();
    for (const [command,...args] of repeat) g[command](...args);
    const pencil = overlay.path().moveTo(100,125).lineTo(180,125);
    for (const [command,...args] of VectorMotion.offset(pencil, -10, 4)) g[command](...args);
    g.stroke();
    for (const [command,...args] of VectorMotion.ribbon(pencil, (_, u) => 4 + 16*u, 8)) g[command](...args);
    g.fill();
});
""")
    assert at(image, 39, 50) != PLATE and at(image, 50, 39) != PLATE and at(image, 60, 50) == PLATE
    assert at(image, 30, 79) != PLATE and at(image, 50, 79) == PLATE and at(image, 72, 79) != PLATE
    assert at(image, 110, 83) != PLATE
    assert at(image, 140, 114) != PLATE and at(image, 140, 112) == PLATE
    assert at(image, 175, 132) != PLATE and at(image, 105, 132) == PLATE
    assert [at(image, x, 22) != PLATE for x in (182, 192, 202, 212, 222)] == [True, False, True, False, True]
    print("PASS distance and tangent sampling, trim spans and seams, contour morph, pivot, repeater, sampled offset and ribbon, springs and remap")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="edit-vector-motion-") as directory:
        exercise(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(directory))
