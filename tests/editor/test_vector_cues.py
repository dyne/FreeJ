"""Cairo draw publication, saved replay, and editor picture parity."""
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from geometry_fixture import save
from test_geometry_cues import command
from test_probe import run

WIDTH, HEIGHT = 320, 180
PLATE = bytes((0x20, 0x40, 0x60))


def q(num, den=1):
    return {"num": num, "den": den}


def decoded(path):
    return run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:v:0",
                "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]).stdout


def sample(script_test, root, name, statements):
    script = root / (name + ".js")
    frame = root / (name + ".bgra")
    script.write_text("""
const plate = new VectorLayer(320,180);
plate.color(0x204060ff);
plate.fillRect(0,0,320,180);
if (!add_layer(plate)) throw Error("failed to attach the plate");
plate.start();
const overlay = new VectorLayer(320,180);
if (!add_layer(overlay)) throw Error("failed to attach the overlay");
overlay.set_blit("SRCALPHA");
overlay.start();
set_clear_all();
""" + statements + "\nquit();\n")
    env = dict(os.environ, HOME=str(root), SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    result = subprocess.run([script_test, "sample-frame", script, frame], cwd=root,
                            env=env, capture_output=True, timeout=15)
    assert result.returncode == 0, (name, result.stdout, result.stderr)
    raw = frame.read_bytes()
    assert len(raw) == WIDTH * HEIGHT * 4
    rgb = bytearray(len(raw) // 4 * 3)
    rgb[0::3], rgb[1::3], rgb[2::3] = raw[2::4], raw[1::4], raw[0::4]
    return bytes(rgb)


def at(frame, x, y):
    i = (y * WIDTH + x) * 3
    return frame[i:i + 3]


def play(commands):
    return f"overlay.draw(g => {{ for (const [op,...a] of {json.dumps(commands)}) g[op](...a); }});"


def make_frames():
    def marks(x, angle):
        return [
            ["clear"], ["save"], ["translate", x, 70], ["rotate", angle], ["scale", 1.25, 1],
            ["setFillRule", "evenodd"], ["color", 0xf0b060a0],
            ["moveTo", -28, 0], ["bezierCurveTo", -28, -34, 28, -34, 28, 0],
            ["quadraticCurveTo", 0, 52, -28, 0], ["closePath"],
            ["moveTo", -8, 0], ["bezierCurveTo", -8, -14, 8, -14, 8, 0],
            ["quadraticCurveTo", 0, 18, -8, 0], ["closePath"], ["fill"],
            ["setLineCap", "round"], ["setLineWidth", 3], ["color", 0xefffffff],
            ["moveTo", -28, 34], ["quadraticCurveTo", 0, 50, 28, 34], ["stroke"], ["restore"],
        ]

    return [
        marks(80, 0),
        marks(172, 0.15),
        [["clear"], ["color", 0xffffffff], ["moveTo", 20, 10], ["lineTo", 90, 10], ["trimStroke", 0.5, 0.5]],
        [
            ["clear"], ["color", 0xffffffff], ["setLineWidth", 2], ["setLineJoin", "bevel"],
            ["setMiterLimit", 3], ["moveTo", 10, 30], ["lineTo", 100, 30],
            ["trimStroke", 0.2, 0.6, 0.1],
            ["setLineDash", [6, 6], 0], ["setDashOffset", 2],
            ["moveTo", 10, 40], ["lineTo", 100, 40], ["stroke"],
            ["save"], ["rect", 120, 20, 32, 30], ["clip"], ["beginGroup"],
            ["color", 0xff4040ff], ["fillRect", 110, 30, 35, 10], ["fillRect", 130, 30, 30, 10],
            ["endGroup", 0.5], ["restore"],
            ["beginGroup"], ["transform", 1, 0, 0, 1, 2, 0],
            ["beginLinearGradient", 190, 60, 270, 60],
            ["addGradientStop", 0, 0xff0000ff], ["addGradientStop", 1, 0x0000ffff],
            ["useGradient"], ["fillRect", 190, 50, 80, 20],
            ["beginMask"], ["color", 0xffffff80], ["fillRect", 200, 50, 60, 20],
            ["endMask"], ["endGroup"],
            ["beginRadialGradient", 240, 100, 0, 240, 100, 20],
            ["addGradientStop", 0, 0xffffffff], ["addGradientStop", 1, 0xffffff00],
            ["useGradient"], ["fillRect", 220, 80, 40, 40],
            ["beginGroup"], ["color", 0xf0f0f0ff], ["fillRect", 30, 95, 60, 30],
            ["beginMask"], ["clear", 0xffffffff], ["rect", 50, 100, 20, 20], ["erase"],
            ["endMask"], ["endGroup"],
        ],
    ]


def exercise(cli, script_test, driver, example, root):
    frames = make_frames()
    cue = dict(format="freej-vector-cue", version=1, canvas=dict(width=WIDTH, height=HEIGHT),
               alpha="straight-rgba8", cadence=q(25), seed=0, layers=["ink"],
               frames=[dict(controls={}, layers=[marks]) for marks in frames])
    cue_path = root / "ink.json"
    export = "overlay.exportCue('ink.json', " + json.dumps(json.dumps(cue)) + ");"
    assert sample(script_test, root, "export", export) == PLATE * (WIDTH * HEIGHT)
    sha = hashlib.sha256(cue_path.read_bytes()).hexdigest()
    live = [sample(script_test, root, f"live-{i}", play(frame)) for i, frame in enumerate(frames)]
    assert at(live[0], 80, 70) == PLATE, "footage must show through the compound Bézier hole"
    assert at(live[0], 80, 50) != PLATE and at(live[0], 175, 70) == PLATE
    assert at(live[1], 80, 50) == PLATE and live[2] == PLATE * (WIDTH * HEIGHT)
    motion = live[3]
    assert at(motion, 41, 29) != PLATE and at(motion, 35, 29) == at(motion, 75, 29) == PLATE
    assert at(motion, 11, 39) != PLATE and at(motion, 15, 39) == PLATE
    assert at(motion, 119, 35) == PLATE and at(motion, 124, 35) == at(motion, 134, 35) != PLATE
    assert at(motion, 196, 60) == PLATE and at(motion, 267, 60) == PLATE
    assert at(motion, 206, 60)[0] > at(motion, 256, 60)[0]
    assert at(motion, 240, 100)[0] > at(motion, 250, 100)[0] > PLATE[0]
    assert at(motion, 45, 110) != PLATE and at(motion, 55, 110) == PLATE
    winding = copy.deepcopy(frames[0])
    next(command for command in winding if command[0] == "setFillRule")[1] = "nonzero"
    assert at(sample(script_test, root, "winding", play(winding)), 80, 70) != PLATE

    preserved = sample(script_test, root, "rollback", play(frames[0]) + """
function reject(fn) {
    try { fn(); } catch (e) { if (e instanceof Error) return; throw e; }
    throw Error("expected a drawing error");
}
let expired;
reject(() => overlay.draw(g => { g.clear(); g.lineWidth = 5; g.fillRect(0,0,20,20); throw Error("rollback"); }));
reject(() => overlay.draw(g => { g.clear(); reject(() => g.scale(0,1)); }));
reject(() => overlay.draw(g => { g.clear(); reject(() => overlay.fillRect(0,0,20,20)); }));
reject(() => overlay.draw(g => { g.clear(); reject(() => overlay.draw(h => h.clear())); }));
reject(() => overlay.draw(g => { g.clear(); g.save(); }));
reject(() => overlay.draw(g => { expired=g; g.clear(); return Promise.resolve(); }));
reject(() => expired.clear());
reject(() => overlay.draw(g => { expired=g; g.clear(); return {get then() {
    expired.clear();
}}; }));
""")
    assert preserved == live[0]
    accumulated = sample(script_test, root, "accumulate", play(frames[0]) + """
overlay.draw(g => {
    g.color(0xff0000ff);
    g.fillRect(8,8,10,10);
});
""")
    assert at(accumulated, 10, 10) == b"\xff\0\0" and at(accumulated, 80, 50) == at(live[0], 80, 50)

    # Reuse the same layer through backwards/repeated requests with older pixels present.
    replay = f"function seek(i) {{ overlay.cueFrame('ink.json','{sha}',i,0); }}\n"
    for i, expected in enumerate(live):
        seq = replay + f"seek(1); seek(0); seek(2); seek({i});"
        assert sample(script_test, root, f"saved-{i}", seq) == expected
    assert sample(script_test, root, "bad-replay", replay + """
seek(0);
try {
    overlay.cueFrame('ink.json', '0'.repeat(64), 1, 0);
    throw 'accepted a bad pin';
} catch (e) {
    if (!(e instanceof Error)) throw e;
}
""") == live[0]

    for i, invalid in enumerate((
        [["fill"]],
        [["clear"], ["bezierCurveTo", 1, 2, 3, 4, 5, 6]],
        [["clear"], ["restore"]],
        [["clear"], ["save"]],
        [["clear"], ["setFillRule", "unknown"]],
        [["clear"], ["scale", 0, 1]],
        [["clear"], ["quadraticCurveTo", 1, 2]],
        [["clear"], ["setLineDash", [0, 0]]],
        [["clear"], ["beginMask"], ["endMask"]],
        [["clear"], ["beginGroup"], ["save"], ["endGroup"], ["restore"]],
        [["clear"], ["beginLinearGradient", 0, 0, 5, 5], ["addGradientStop", 0, 0], ["useGradient"]],
    )):
        bad = copy.deepcopy(cue)
        bad["frames"][0]["layers"][0] = invalid
        name = f"invalid-{i}.json"
        sample(script_test, root, f"rejected-{i}", f"""
try {{
    overlay.exportCue({json.dumps(name)}, {json.dumps(json.dumps(bad))});
    throw 'invalid cue was published';
}} catch (e) {{
    if (!(e instanceof Error)) throw e;
}}
""")
        assert not (root / name).exists()

    footage = root / "plate.mkv"
    run(["ffmpeg", "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "320x180",
         "-framerate", "25", "-i", "-", "-c:v", "ffv1", "-pix_fmt", "bgr0", footage],
        input=PLATE * (WIDTH * HEIGHT * len(frames)))
    binding = dict(id="vector", path=cue_path.name, sha256=sha, at=q(0),
                   range=dict(start=0, end=len(frames)), layers=[0], fit="fit")
    project = root / "project.json"
    doc = dict(format="freej-edit", version=2, id="Standalone", revision=1,
               assets=[dict(id="footage", path=footage.name)], tracks=[dict(id="video", kind="video")],
               clips=[dict(id="plate", asset="footage", track="video", at=q(0), stream=0,
                           range=dict(unit="frames", start=0, end=len(frames)), fade_in=q(0), fade_out=q(0),
                           transform=dict(fit="fill", rotation=0, crop=None))],
               cadence=q(25), audio=dict(sample_rate=48000, channels=1),
               layouts=[dict(id="Landscape", canvas=dict(width=WIDTH, height=HEIGHT))],
               default_layout="Landscape", geometry_cues=[binding])
    save(project, doc)
    observed = root / "seeks"
    observed.mkdir()
    order = [2, 3, 0, 1, 3, 0, 2]
    subprocess.run([driver, project, "Landscape", observed], cwd=root, input=" ".join(map(str, order)),
                   text=True, check=True, timeout=25)
    for i, target in enumerate(order):
        assert (observed / f"{i}.rgb").read_bytes() == live[target], ("editor seek differs", i, target)
    for verb in ("render", "preview"):
        output = root / f"{verb}.mkv"
        command(cli, root, verb, project, "-o", output)
        assert decoded(output) == b"".join(live), f"editor {verb} and live Cairo differ"
    report = command(cli, root, "verify", project, root / "render.mkv", "--target", "technical")
    assert report["identity"]["geometry_cues"]["vector"] == sha

    portrait = copy.deepcopy(doc)
    portrait["layouts"] = [dict(id="Portrait", canvas=dict(width=180, height=320))]
    portrait["default_layout"] = "Portrait"
    portrait_project = root / "portrait.json"
    save(portrait_project, portrait)
    portrait_output = root / "portrait.mkv"
    command(cli, root, "render", portrait_project, "-o", portrait_output)
    scaled = decoded(portrait_output)
    def portrait_at(x, y):
        i = (y * 180 + x) * 3
        return scaled[i:i + 3]
    assert portrait_at(45, 80) == PLATE and portrait_at(45, 148) == PLATE
    assert portrait_at(45, 137) != PLATE, "contained overlay renders at the portrait scale"

    binding["sha256"] = "0" * 64
    save(project, doc)
    assert command(cli, root, "validate", project, error=True)["error"]["code"] == "invalid_geometry_cue"
    bad_path = root / "bad.json"
    bad = copy.deepcopy(cue)
    bad["frames"][0]["layers"][0].append(["script", "throw Error()"])
    save(bad_path, bad)
    binding.update(path=bad_path.name, sha256=hashlib.sha256(bad_path.read_bytes()).hexdigest())
    save(project, doc)
    assert command(cli, root, "validate", project, error=True)["error"]["code"] == "invalid_geometry_cue"

    # Version 1 GeometryLayer cues still bind through the same field.
    geo_path = root / "legacy.json"
    save(geo_path, dict(format="freej-geometry-cue", version=1, canvas=cue["canvas"],
                        alpha=cue["alpha"], cadence=q(25), seed=0, layers=["ink"], paths=[],
                        frames=[dict(controls={}, layers=[[["clear", 0x406080ff]]])]))
    binding.update(path=geo_path.name, sha256=hashlib.sha256(geo_path.read_bytes()).hexdigest(),
                   range=dict(start=0, end=1))
    save(project, doc)
    output = root / "legacy.mkv"
    command(cli, root, "render", project, "-o", output)
    assert decoded(output) == bytes((0x40, 0x60, 0x80)) * (WIDTH * HEIGHT) + live[2] * (len(frames) - 1)

    env = dict(os.environ, HOME=str(root), SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    result = subprocess.run([cli, "-s", "320x180", "-j", example], cwd=root, env=env,
                            capture_output=True, text=True, timeout=20)
    assert result.returncode == 1, result.stderr
    example_binding = json.loads(next(line.removeprefix("VECTOR_CUE ") for line in result.stdout.splitlines()
                                      if line.startswith("VECTOR_CUE ")))
    example_cue = root / example_binding["path"]
    assert hashlib.sha256(example_cue.read_bytes()).hexdigest() == example_binding["sha256"]
    example_binding["range"]["end"] = len(frames) - 1
    doc["geometry_cues"] = [example_binding]
    save(project, doc)
    command(cli, root, "validate", project)
    print("PASS atomic redraw, rollback, compound curved hole, alpha over footage, live/seek/preview/render parity, rejected cues, gradients, trim, dash, groups, masks, and legacy replay")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="edit-vector-cues-") as directory:
        exercise(*(Path(arg).resolve() for arg in sys.argv[1:]), Path(directory))
