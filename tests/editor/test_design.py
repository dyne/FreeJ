"""Role resolution, safe-area placement, numeric motion and live script parity."""
import copy
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
repo = Path(__file__).resolve().parents[2]
scripts = repo / ".agents/skills/freej-edit/scripts"
sys.path.insert(0, str(scripts))
sys.path.insert(0, str(repo / "doc/editor-demo"))
from design_study import make_project
from freej_edit import EditError, edit
from interview import q, write
from keynote_fixture import create

cli = Path(sys.argv[1]).resolve()
os.environ["FREEJ_BIN"] = str(cli)


def run(directory):
    font = directory / "DejaVuSans.ttf"
    shutil.copyfile(repo / "tests/editor/fonts" / font.name, font)
    doc = make_project(font)
    # Isolate the visual contracts using a one-second excerpt from the native fixture.
    doc["assets"] = [dict(doc["assets"][0], path=os.path.relpath(repo / "doc/editor-demo/interview.mov", directory))]
    doc["tracks"] = doc["tracks"][:1]
    doc["clips"] = doc["clips"][:1]
    doc["clips"][0]["range"]["end"] = q(1)
    del doc["audio_reactions"]
    cue = dict(doc["titles"][1], text="Marée", begin=q(0), end=q(1))
    doc["titles"] = [cue]
    doc["canvas"] = {"width": 360, "height": 640}
    project = directory / "sequence.json"

    def report(command="validate", *args):
        write(project, doc)
        return edit(command, project, *args)

    info = report()["resolved"]["titles"][0]
    bounds = info["painted_bounds"]
    assert info["role"] == "quote" and info["anchor"] == "bottom-left"
    assert bounds["x"] == 24 and bounds["y"] + bounds["height"] == 640 - 24 - 36
    assert not info["safe_overflow_edges"]
    report("swatch", "--frame", 0, "-o", directory / "styled")

    # An independently materialized title must paint the same pixels.
    role = copy.deepcopy(doc["design"]["roles"]["quote"])
    role.update(size=26, wrap_width=286, foreground="#fff5dbff", background="#102126ed")
    del role["anchor"]
    role["transform"].update(x=bounds["x"], y=bounds["y"])
    doc["titles"] = [{**role, **{k: v for k, v in cue.items() if k != "role"}}]
    report("swatch", "--frame", 0, "-o", directory / "inline")
    assert (directory / "styled/after.bmp").read_bytes() == (directory / "inline/after.bmp").read_bytes()

    doc["titles"] = [cue]
    cue["size"] = 20
    assert report()["resolved"]["titles"][0]["raster_height"] < info["raster_height"]
    for field, value in (("role", "missing"), ("foreground", "$missing"), ("anchor", "middle")):
        cue[field] = value
        try:
            report()
        except EditError as error:
            assert error.report["error"]["field"] == "/titles/0/" + field
        else:
            raise AssertionError(f"accepted invalid {field}")
        del cue[field]
        cue["role"] = "quote"

    doc["clips"][0]["transform"]["controls"] = {"x": {
        "value": 0, "keys": [{"at": q(0), "value": 0}, {"at": {"num": 4, "den": 25}, "value": 64}],
        "interpolation": "ease-in-out"}}
    positions = [report("explain", "--frame", frame)["video"][0]["controls"]["x"] for frame in range(5)]
    assert positions == [0, 10, 32, 54, 64], positions

    show = directory / "show.js"
    show.write_text(f'include({json.dumps(str(scripts / "design_text.js"))});\n' + """
const project = JSON.parse(read_file("sequence.json", "utf-8"));
const cue = project.titles[0];
const resolved = resolve_title_style(JSON.stringify(project.design), JSON.stringify(cue), "portrait");
if (resolved.text !== "Marée" || resolved.size !== 20 || resolved.wrap_width !== 286 || resolved.foreground !== "#fff5dbff")
    throw new Error("role/format/cue precedence");
const layer = new TextLayer();
add_layer(layer);
layer.start();
const result = applyDesignText(layer, project.design, cue, 360, 640);
if (result.x !== 24 || result.y >= 580 || !result.differences.includes("padding"))
    throw new Error(JSON.stringify(result));
run();
echo("Design text frame complete");
quit();
""")
    live = subprocess.run([cli, "-c", "-D", "1", "-s", "360x640", "-j", show], cwd=directory,
                          env={**os.environ, "HOME": str(directory), "SDL_VIDEODRIVER": "dummy"},
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
    assert live.returncode == 1 and b"Design text frame complete" in live.stdout, live.stdout[-2000:]

    fixture = directory/"keynote"
    create(fixture, portrait=True)
    project = fixture/"subtitle-layouts.json"
    doc = json.loads(project.read_text())
    layouts = report()["resolved"]["layouts"]
    assert layouts[0]["subtitle_style"] == {"visible": False}
    portrait = layouts[1]["subtitle_style"]
    assert portrait["role"] == "caption" and portrait["size"] == 54 and portrait["wrap_width"] == 912
    assert portrait["anchor"] == "top-center" and portrait["font"]["path"].endswith("DejaVuSans.ttf")
    assert portrait["safe_area"] == {"x":64,"y":1450,"width":952,"height":374}
    doc["default_layout"] = "Portrait"
    baseline, = report("explain","--frame",325)["subtitles"]
    doc["design"]["formats"] = {"portrait": {"caption": {
        "size": 37, "wrap_width": 410, "anchor": "bottom-right", "foreground": "#ffedb9ff",
    }}}
    styled = report()["resolved"]["subtitle_style"]
    assert styled["size"] == 37 and styled["wrap_width"] == 410 and styled["anchor"] == "bottom-right"
    changed, = report("explain","--frame",325)["subtitles"]
    assert changed["painted_bounds"]["y"] > baseline["painted_bounds"]["y"]
    assert (changed["cue"], changed["begin"], changed["end"]) == (baseline["cue"], baseline["begin"], baseline["end"])
    for key, value in (("role","missing"), ("box","missing")):
        style = doc["layouts"][1]["subtitle_style"]
        previous = style[key]
        style[key] = value
        try:
            report()
        except EditError as error:
            assert error.report["error"]["field"] == "/layouts/1/subtitle_style/" + key
        else:
            raise AssertionError(f"accepted invalid subtitle {key}")
        style[key] = previous
    print("PASS per-layout subtitle role, format override, safe anchor and unchanged source cue")


with tempfile.TemporaryDirectory() as work:
    run(Path(work))
