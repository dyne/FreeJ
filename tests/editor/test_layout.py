"""Exercise the shipped archive scenes in the show host and the headless renderer."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[2]
cli = Path(sys.argv[1]).resolve()
assets = {"font": str(repo / "tests/editor/fonts/DejaVuSans.ttf"),
          "piksel": str(repo / "doc/images/freej-at-piksel2005.jpg"),
          "wintercamp": str(repo / "doc/images/dyne-at-wintercamp.jpg")}


def headless(directory, scene, output=None, valid=True):
    path = directory / "scene.json"
    path.write_text(json.dumps(scene))
    args = [cli, "edit", "layout", path, "--json"]
    if output:
        args.extend(["-o", directory / output])
    result = subprocess.run(args, capture_output=True, timeout=10)
    report = json.loads(result.stdout)
    assert report["ok"] == valid, report
    assert result.returncode == (0 if valid else 2), result
    return report


def pixels(path):
    env = os.environ.copy()
    env.pop("LD_LIBRARY_PATH", None)
    return subprocess.check_output(["ffmpeg", "-v", "error", "-i", path, "-f", "rawvideo",
                                    "-pix_fmt", "rgba", "-threads", "1", "-"], env=env)


def test(directory):
    js = "include(" + json.dumps(str(repo / "doc/editor-demo/layouts/layouts.js")) + ");\n"
    js += "include(" + json.dumps(str(repo / "doc/editor-demo/layouts/motion.js")) + ");\n"
    js += "const moviePath = " + json.dumps(str(repo / "doc/editor-demo/interview.mov")) + ";\n"
    js += "const assets = " + json.dumps(assets) + ";\n"
    js += """
const panel = new ImageLayer();
for (const [w,h] of [[640,360],[360,640]]) {
    for (const name of ["split","cover","contact-sheet","lower-third"]) {
        const scene = archiveLayout(name,w,h,assets);
        const file = name+"-"+w+".png";
        const report = panel.layout(scene,file);
        if (JSON.stringify(measure_layout(scene)) !== JSON.stringify(report)) throw new Error("measurement differs");
        if (!panel.w || panel.w !== w || panel.h !== h) throw new Error("layer geometry");
        echo("SCENE " + JSON.stringify({file,name,scene,report}));
        if (w === 640 && name === "split") { add_layer(panel); panel.start(); }
        run();
    }
}
let rejected = false;
try { panel.layout({width:42,height:42,root:{id:"a",children:[{id:"a"}]}}); }
catch (e) { rejected=true; }
if (!rejected || panel.w !== 360 || panel.h !== 640) throw new Error("failed layout replaced layer");
const movie = new MovieLayer(moviePath);
const drawing = new GeometryLayer(16, 8);
add_layer(movie);
add_layer(drawing);
const slots = measure_layout({width:640,height:360,root:{id:"stage",direction:"row",children:[
    {id:"picture",height:"grow"}, {id:"scope",width:160,height:"grow"}]}}).boxes;
const view = {width:640,height:360};
const box = {x:20,y:10,width:100,height:40};
const cue = {at:3, enter:{frames:4,edge:"left",ease:"linear",fade:true},
             hold:2, exit:{frames:4,edge:"bottom",ease:"linear",fade:true}};
const sample = layoutTransition(view,box,cue);
for (const [frame,x,y,alpha] of [[13,20,360,0],[3,-100,10,0],[5,-40,10,.5],
                                 [7,20,10,1],[9,20,10,1],[11,20,185,.5],[1,-100,10,0]]) {
    const b = sample(frame);
    if (b.x !== x || b.y !== y || b.opacity !== alpha) throw new Error("cue sample " + frame);
    movie.place(b, "cover");
}
const mid = interpolateLayoutBox(box,{x:0,y:0,width:640,height:360,opacity:0},.5);
if (mid.x!==10 || mid.y!==5 || mid.width!==370 || mid.height!==200 || mid.opacity!==.5)
    throw new Error("slot interpolation");
const quiet = layoutTransition(view,box,{...cue,reducedMotion:true})(5);
if (quiet.x!==20 || quiet.y!==10 || quiet.opacity!==.5) throw new Error("reduced motion");
try { movie.place({...box,opacity:1.5}); throw new Error("accepted bad alpha"); }
catch (e) { if (!String(e).includes("opacity")) throw e; }
// 25x15 gives a 20x10 outline. Halfway around is the opposite corner.
const drawn = [], tips = [];
const pen = {w:25,h:15,color(){},clear(){},circle_fill(){},
             line(...args){drawn.push(args)},pixel(...args){tips.push(args)}};
traceLayoutBorder(pen,.5);
if (JSON.stringify(drawn)!=="[[2,2,22,2],[22,2,22,12]]" ||
    JSON.stringify(tips)!=="[[22,12]]") throw new Error("border path or spark position");
traceLayoutBorder(drawing,.625);
movie.place(slots.picture, "cover");
drawing.place(slots.scope);
movie.start();
drawing.start();
run();
movie.place(null);
try { drawing.place({...slots.scope, width:-1}); throw new Error("accepted bad box"); }
catch (e) { if (!String(e).includes("bounds")) throw e; }
drawing.place(slots.picture, "stretch");
run();
echo("LAYOUT_TEST_DONE");
quit();
"""
    (directory / "gallery.js").write_text(js)
    show = subprocess.run([cli, "-c", "-D", "1", "-s", "640x360", "-j", "gallery.js"], cwd=directory,
                          env={**os.environ, "SDL_VIDEODRIVER": "dummy"}, capture_output=True, timeout=30)
    log = (show.stdout + show.stderr).decode()
    assert "LAYOUT_TEST_DONE" in log and show.returncode in (0, 1), log
    scenes = [json.loads(line.split("SCENE ", 1)[1]) for line in log.splitlines() if line.startswith("SCENE ")]
    assert len(scenes) == 8
    for case in scenes:
        scene, name = case["scene"], case["name"]
        w, h = scene["width"], scene["height"]
        filename = case["file"]
        cli_png = "cli-" + filename
        report = headless(directory, scene, cli_png)
        assert report == case["report"]
        assert (directory / filename).read_bytes() == (directory / cli_png).read_bytes()
        boxes = report["boxes"]
        for box in boxes.values():
            assert box["width"] > 0 and box["height"] > 0
            assert 0 <= box["x"] <= w-box["width"] and 0 <= box["y"] <= h-box["height"]
        if name == "split":
            axis = "x" if w > h else "y"
            assert boxes["portrait"][axis] < boxes["story"][axis]
            assert boxes["title"]["lines"] == 2
            # At least one dark, opaque glyph is painted inside the measured title.
            raw = pixels(directory / filename)
            title = boxes["title"]
            assert any(raw[(y*w+x)*4:(y*w+x)*4+4] == bytes([25, 28, 26, 255])
                       for y in range(title["y"], title["y"] + title["height"])
                       for x in range(title["x"], title["x"] + title["width"]))
        elif name == "cover":
            assert boxes["hero"]["width"] == w and boxes["hero"]["height"] == h
            assert boxes["plate"]["y"] + boxes["plate"]["height"] == h-21
        elif name == "contact-sheet":
            assert boxes["piksel"]["x" if w > h else "y"] < boxes["wintercamp"]["x" if w > h else "y"]
        else:
            assert pixels(directory / filename)[:4] == bytes(4)
    # A local 2:1 test image reveals cover vs contain and transparent gutters.
    solid = {"width": 4, "height": 2, "root": {"id": "red", "background": "#ff0000ff"}}
    headless(directory, solid, "red.png")
    canvas = {"width": 4, "height": 4, "root": {"id": "photo", "image": "red.png", "imageFit": "contain"}}
    headless(directory, canvas, "contain.png")
    raw = pixels(directory / "contain.png")
    assert raw[:16] == bytes(16) and raw[16:32] == bytes([255, 0, 0, 255])*4 and raw[-16:] == bytes(16)
    canvas["root"]["imageFit"] = "cover"
    headless(directory, canvas, "cover.png")
    assert pixels(directory / "cover.png") == bytes([255, 0, 0, 255])*16
    # The same named stage can occupy independent rectangles in two canvases.
    for w, h, top, stage_height in ((1920, 1080, 0, 1080), (1080, 1920, 620, 608)):
        stage = {"id": "stage", "width": w, "height": stage_height}
        children = [{"id": "upper", "height": top}, stage] if top else [stage]
        if top:
            children += [{"id":"lower","height":692},
                         {"id":"caption-region","width":1080,"height":520,
                          "overlay":{"anchor":"top-left","x":0,"y":1400,"z":1}}]
        scene = {"width": w, "height": h, "root": {"id": "frame", "children": children}}
        boxes = headless(directory, scene)["boxes"]
        measured = boxes["stage"]
        assert [measured[key] for key in ("x", "y", "width", "height")] == [0, top, w, stage_height]
        if top:
            captions = boxes["caption-region"]
            assert [captions[k] for k in ("x","y","width","height")] == [0,1400,1080,520]
            assert measured["y"]+measured["height"] < captions["y"]
    print("PASS portrait Clay subtitle box begins below the slide")
    # A higher z wins even when declared first. Check the straight-alpha result.
    layers = {"width": 2, "height": 2, "root": {"id": "page", "children": [
        {"id": "blue", "width": 1, "height": 1, "background": "#0000ff80", "overlay": {"z": 2}},
        {"id": "red", "width": 1, "height": 1, "background": "#ff000080", "overlay": {"z": 1}}]}}
    headless(directory, layers, "blend.png")
    assert pixels(directory / "blend.png") == bytes([85, 0, 170, 192]) + bytes(12)
    headless(directory, layers, "red.png", valid=False)
    assert pixels(directory / "red.png") == bytes([255, 0, 0, 255])*8
    for bad in [{"id": "bad", "width": -1}, {"id": "bad", "children": "x"},
                {"id": "bad", "direction": "diagonal"}, {"id": "bad", "image": "missing"},
                {"id": "bad", "text": "missing font"}, {"id": "bad", "typo": 1}]:
        headless(directory, dict(layers, root=bad), "failed.png", valid=False)
        assert not (directory / "failed.png").exists()


with tempfile.TemporaryDirectory() as temp:
    test(Path(temp))
