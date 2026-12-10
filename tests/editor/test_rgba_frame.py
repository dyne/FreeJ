"""Exact transparent export, atomic script readback, and the glowing stroke recipe."""
from fractions import Fraction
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


def q(n, d=1):
    return {"num": n, "den": d}


def sequence(w, h):
    return dict(format="freej-edit", version=2, id="Alpha", revision=1, assets=[], tracks=[], clips=[],
                cadence=q(24), audio=dict(sample_rate=48000, channels=1), canvas=dict(width=w, height=h))


def at(buffer, width, x, y):
    index = (y * width + x) * 4
    return tuple(buffer[index:index + 4])


def alpha_frame(cli, root, project, time, mode="straight", suffix=".rgba"):
    output = root / ("frame-" + str(time).replace("/", "-") + "-" + mode + suffix)
    report = command(cli, root, "frame", project, "--time", time, "--alpha", mode, "-o", output)
    data = output.read_bytes()
    if suffix == ".png":
        data = run(["ffmpeg", "-v", "error", "-i", output, "-f", "rawvideo", "-pix_fmt", "rgba", "-"]).stdout
    assert len(data) == report["width"] * report["height"] * 4
    assert report["stride"] == report["width"] * 4 and report["alpha"] == mode
    return data, report


def js_glow(driver, helper, root):
    root.mkdir()
    script = root / "glow.js"
    script.write_text(f"include({json.dumps(str(helper))});\n" + """
const width = 64, height = 48;
const layer = new VectorLayer(width, height);
const path = [["moveTo", 12, 24], ["lineTo", 52, 24]];
const base = {width: 4, wideRadius: 6, narrowRadius: 3};
const modes = [base, {...base, coreOpacity: 0}, {...base, wideGain: 0, coreOpacity: 0},
               {...base, narrowGain: 0, coreOpacity: 0}];

function snapshot(mode) {
    const frame = layer.rgba(mode);
    if (frame.width !== width || frame.height !== height || frame.stride !== width * 4 ||
        frame.alpha !== mode || !(frame.pixels instanceof Uint8Array))
        throw Error("incorrect RGBA buffer metadata");
    return frame.pixels;
}

layer.clear(0x80402080);
const old = snapshot("premultiplied");
if (old.slice(0, 4).join() !== "64,32,16,128") throw Error("incorrect Cairo association");
layer.draw(g => {
    g.clear();
    if (snapshot("premultiplied").slice(0,4).join() !== "64,32,16,128")
        throw Error("snapshot exposed the unpublished canvas");
});
if (snapshot("straight").slice(0,4).join() !== "0,0,0,0")
    throw Error("snapshot did not advance after publication");
old[0] = 77;
if (snapshot("premultiplied")[0] !== 0) throw Error("export shares writable storage");

const frames = [[["clear"]], ...modes.map(o => [["clear"], ...VectorGlow.stroke(path, o)])];
for (const commands of frames) {
    layer.draw(g => {
        for (const [command, ...args] of commands) g[command](...args);
    });
    for (const mode of ["straight", "premultiplied"])
        echo("RGBA " + JSON.stringify(Array.from(snapshot(mode))));
}
try {
    layer.draw(g => { g.clear(); g.blurMask(2); });
    throw "accepted blur outside an alpha mask";
} catch (error) { if (!(error instanceof Error)) throw error; }
layer.exportCue("glow.json", JSON.stringify({
    format:"freej-vector-cue", version:1, canvas:{width,height}, cadence:{num:100,den:1},
    alpha:"straight-rgba8", seed:0, layers:["glow"],
    frames:frames.map(commands => ({controls:{},layers:[commands]}))
}));
quit();
""")
    env = dict(os.environ, HOME=str(root), SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    result = subprocess.run([driver, "sample-frame", script, root / "screen.bgra"], cwd=root,
                            env=env, capture_output=True, timeout=20)
    assert result.returncode == 0, (result.stdout[-3000:], result.stderr)
    captures = [bytes(json.loads(line[5:])) for line in result.stdout.splitlines() if line.startswith(b"RGBA ")]
    assert len(captures) == 10
    return captures


def glow_export(cli, driver, helper, root):
    live = js_glow(driver, helper, root)
    project = root / "glow-sequence.json"
    document = sequence(64, 48)
    cue = root / "glow.json"
    document["geometry_cues"] = [dict(id="glow", path=cue.name, sha256=hashlib.sha256(cue.read_bytes()).hexdigest(),
                                     at=q(0), range=dict(start=0, end=5), layers=[0], fit="fit")]
    save(project, document)
    captures = []
    for frame in (0, 4, 1, 3, 2):
        data, report = alpha_frame(cli, root, project, f"{frame}/100")
        assert data == live[2 * frame], (frame, "straight")
        premul, _ = alpha_frame(cli, root, project, f"{frame}/100", "premultiplied")
        assert premul == live[2 * frame + 1], (frame, "premultiplied")
        expected_time = Fraction(frame, 100)
        assert report["time"] == q(expected_time.numerator, expected_time.denominator)
        assert report["frame"] == 0  # Cue changes occur between 24 fps output ticks.
        captures.append(data)
    blank, wide, full, narrow, both = captures
    assert not any(blank)
    assert at(wide, 64, 32, 34)[3] > 0 and not at(narrow, 64, 32, 34)[3]
    assert at(narrow, 64, 32, 29)[3] > 0
    assert at(full, 64, 32, 34) == at(both, 64, 32, 34)
    assert at(full, 64, 32, 24) == (255, 255, 255, 255) and at(both, 64, 32, 24)[3] < 255

    png, _ = alpha_frame(cli, root, project, "1/100", suffix=".png")
    assert png == full
    by_frame = root / "first.rgba"
    report = command(cli, root, "frame", project, "--frame", 0, "--alpha", "straight", "-o", by_frame)
    assert report["time"] == q(0) and by_frame.read_bytes() == blank
    for extra in (
        ["--time", "5/100", "--alpha", "straight", "-o", root / "past.rgba"],
        ["--frame", 0, "--time", "0", "--alpha", "straight", "-o", root / "duplicate-time.rgba"],
        ["--time", "0", "--alpha", "premultiplied", "-o", root / "associated.png"],
        ["--time", "1/0", "--alpha", "straight", "-o", root / "zero-denominator.rgba"],
        ["--time", "1/100", "--alpha", "straight", "-o", by_frame],
    ):
        command(cli, root, "frame", project, *extra, error=True)
    assert by_frame.read_bytes() == blank and not (root / "associated.png").exists()


def clip_alpha(cli, root):
    root.mkdir()
    footage = root / "clip.mkv"
    rgb = bytes((0x80, 0x40, 0x20))
    run(["ffmpeg", "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", "8x4",
         "-framerate", "25", "-i", "-", "-c:v", "ffv1", "-pix_fmt", "bgr0", footage], input=rgb * (8 * 4 * 3))
    doc = sequence(8, 8)
    doc.update(assets=[dict(id="source", path=footage.name)], tracks=[dict(id="video",kind="video")],
               clips=[dict(id="plate", asset="source", track="video", stream=0, at=q(0),
                           range=dict(unit="frames",start=0,end=3), fade_in=q(1,25), fade_out=q(0),
                           transform=dict(fit="fit", rotation=0, crop=None))])
    project = root / "fading.json"
    save(project, doc)
    frame, report = alpha_frame(cli, root, project, "1/50")
    assert report["time"] == q(1,50)
    assert at(frame,8,4,0) == (0,0,0,0)
    assert at(frame,8,4,4) == (*rgb,128)


def scene_alpha(cli, root):
    root.mkdir()
    doc = sequence(8, 8)
    save(root / "scene.json", dict(width=8, height=8, root=dict(id="tinted", background="#80402080")))
    del doc["canvas"]
    doc.update(layouts=[dict(id="Overlay", canvas=dict(width=8,height=8), layout_scene="scene.json")],
               default_layout="Overlay", duration=q(1,24))
    project = root / "art.json"
    save(project, doc)
    frame, _ = alpha_frame(cli, root, project, "0")
    assert at(frame,8,4,4) == (128,64,32,128)
    # Opaque delivery keeps the existing black-backed appearance.
    output = root/"legacy.mkv"
    command(cli,root,"render",project,"-o",output)
    pixels = run(["ffmpeg","-v","error","-i",output,"-f","rawvideo","-pix_fmt","rgb24","-"]).stdout
    assert pixels == bytes((64,32,16))*64


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="edit-rgba-frame-") as directory:
        root = Path(directory)
        cli, script_test, helper = (Path(arg).resolve() for arg in sys.argv[1:])
        glow_export(cli, script_test, helper, root / "glow")
        clip_alpha(cli, root / "clip")
        scene_alpha(cli, root / "scene")
    print("PASS exact-time straight and premultiplied RGBA, atomic live snapshots, clip and layout alpha, PNG, and separate glow halos")
