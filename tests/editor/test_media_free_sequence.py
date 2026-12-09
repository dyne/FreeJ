"""Saved layers supply their own sequence duration and exported pixels."""
import copy
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from geometry_fixture import save
from test_geometry_cues import command
from test_probe import run


def q(num, den=1):
    return {"num": num, "den": den}


def decoded(path):
    return run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:v:0",
                "-pix_fmt", "rgb24", "-f", "rawvideo", "-"]).stdout


def sequence():
    return dict(format="freej-edit", version=2, id="Standalone", revision=1,
                assets=[], tracks=[], clips=[], cadence=q(24), audio=dict(sample_rate=48000, channels=1))


def exercise(cli, root):
    cue_path = root / "cue.json"
    save(cue_path, dict(format="freej-geometry-cue", version=1, canvas=dict(width=8, height=8),
        alpha="straight-rgba8", cadence=q(24), seed=0, paths=[], layers=["ink"],
        frames=[dict(controls={}, layers=[[["clear", 0x204060FF]]])]))
    cue_sha = hashlib.sha256(cue_path.read_bytes()).hexdigest()
    cue = dict(id="ink", path=cue_path.name, sha256=cue_sha, at=q(0),
               range=dict(start=0, end=1), layers=[0], fit="fit")
    project = root / "picture.json"
    geometry = dict(sequence(), canvas=dict(width=8, height=8), geometry_cues=[cue])
    save(project, geometry)
    report = command(cli, root, "validate", project)["resolved"]
    assert report["output_frame_count"] == 1 and report["duration"] == q(1, 24)
    assert report["sources"] == []
    output = root / "geometry.mkv"
    delivery = command(cli, root, "render", project, "-o", output)
    assert delivery["frames"] == 1 and delivery["audio_codec"] is None
    assert delivery["source_sha256"] is None and delivery["identity"]["sources"] == {}
    assert delivery["identity"]["geometry_cues"] == {"ink": cue_sha}
    expected = bytes((0x20, 0x40, 0x60)) * 64
    assert decoded(output) == expected
    command(cli, root, "verify", project, output, "--target", "technical")
    preview = root / "preview.mkv"
    command(cli, root, "preview", project, "-o", preview)
    assert decoded(preview) == expected
    result = command(cli, root, "render", project, "-o", cue_path, error=True)
    assert result["error"]["field"] == "/output"
    assert hashlib.sha256(cue_path.read_bytes()).hexdigest() == cue_sha

    save(project, dict(geometry, duration=q(1, 48)))
    result = command(cli, root, "validate", project, error=True)
    assert result["error"]["field"] == "/geometry_cues"

    font = root / "font.ttf"
    shutil.copyfile(Path(__file__).parent / "fonts/DejaVuSans.ttf", font)
    title = dict(id="caption", text="Hello", begin=q(1, 24), end=q(1, 8),
        font=dict(path=font.name, sha256=hashlib.sha256(font.read_bytes()).hexdigest()),
        size=12, wrap_width=56, align="left", padding=1, foreground="#ffffffff", background="#00000000",
        outline=dict(width=0, color="#00000000"), safe=dict(left=0, top=0, right=0, bottom=0),
        transform=dict(x=2, y=2, scale=q(1), rotation=0))
    title_only = dict(sequence(), layouts=[dict(id="Landscape", canvas=dict(width=64, height=32))],
        default_layout="Landscape", titles=[title])
    save(project, title_only)
    report = command(cli, root, "validate", project)["resolved"]
    assert report["duration"] == q(1, 8) and report["output_frame_count"] == 3
    output = root / "title.mkv"
    command(cli, root, "render", project, "-o", output)
    pixels = decoded(output)
    frame_size = 64 * 32 * 3
    assert len(pixels) == frame_size * 3
    assert not any(pixels[:frame_size])
    assert any(pixels[frame_size:2*frame_size]) and pixels[frame_size:2*frame_size] == pixels[2*frame_size:]
    combined = copy.deepcopy(title_only)
    combined["geometry_cues"] = [dict(cue, at=q(3, 24))]
    save(project, combined)
    report = command(cli, root, "validate", project)["resolved"]
    assert report["duration"] == q(1, 6) and report["output_frame_count"] == 4

    scene = root / "scene.json"
    save(scene, dict(width=16, height=16, root=dict(id="paper", width=16, height=16, background="#003366ff")))
    artwork = dict(sequence(), layouts=[dict(id="Art", canvas=dict(width=16, height=16), layout_scene=scene.name)],
                   default_layout="Art", duration=q(1, 24))
    save(project, artwork)
    output = root / "artwork.mkv"
    report = command(cli, root, "render", project, "-o", output)
    assert report["frames"] == 1
    assert decoded(output) == bytes((0, 0x33, 0x66)) * 256
    del artwork["duration"]
    save(project, artwork)
    result = command(cli, root, "validate", project, error=True)
    assert result["error"]["field"] == "/duration"
    print("PASS one-frame geometry export and verification, title timing, and standalone layout artwork")


def exercise_live_layer(cli, script_test, root, layer, modules):
    width, height = 320, 180  # The native sample-frame viewport.
    if modules:
        plugins = root / ".freej/plugins"
        plugins.mkdir(parents=True)
        for module in ("onecol0r.so", "invert0r.so"):
            shutil.copyfile(modules / module, plugins / module)

    fixtures = {
        "vector": ("""
var layer = new VectorLayer(320, 180);
layer.set_color(32, 64, 96, 255);
layer.fillRect(0, 0, 320, 180);
""", (32, 64, 96)),
        "frei0r": ("""
var layer = new GeneratorLayer(320, 180, "onecol0r");
layer.add_filter(new Filter("Invert0r"));
""", (255, 255, 255)),
    }
    source, rgb = fixtures[layer]
    script = root / "layer.js"
    script.write_text(source + """
if (!add_layer(layer)) throw "could not add standalone layer";
layer.start();
set_clear_all();
quit();
""")
    raw = root / "layer.bgra"
    env = dict(os.environ, HOME=str(root), SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    result = subprocess.run([script_test, "sample-frame", script, raw],
                            cwd=root, env=env, capture_output=True, timeout=15)
    assert result.returncode == 0, (result.stdout, result.stderr)
    assert raw.read_bytes() == bytes((*reversed(rgb), 255)) * (width * height)

    artwork = root / "layer.png"
    run(["ffmpeg", "-v", "error", "-f", "rawvideo", "-pixel_format", "bgra",
         "-video_size", f"{width}x{height}", "-i", raw, "-frames:v", "1", artwork])
    scene = root / "scene.json"
    save(scene, dict(width=width, height=height, root=dict(id="Layer", image=artwork.name, imageFit="contain")))
    project = root / "project.json"
    save(project, dict(sequence(), duration=q(1, 24), layouts=[
        dict(id="Art", canvas=dict(width=width, height=height), layout_scene=scene.name)
    ], default_layout="Art"))
    output = root / "frame.mkv"
    delivery = command(cli, root, "render", project, "-o", output)
    assert delivery["frames"] == 1 and delivery["identity"]["sources"] == {}
    assert decoded(output) == bytes(rgb) * (width * height)
    command(cli, root, "verify", project, output, "--target", "technical")
    print(f"PASS {layer} live pixels and exact still export with no media clips")


if __name__ == "__main__":
    cli = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="edit-media-free-") as directory:
        root = Path(directory)
        if len(sys.argv) > 2:
            modules = Path(sys.argv[4]) if len(sys.argv) > 4 else None
            exercise_live_layer(cli, Path(sys.argv[2]).resolve(), root, sys.argv[3], modules)
        else:
            exercise(cli, root)
