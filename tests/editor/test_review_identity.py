"""Verify the snapshot consumed by the actual picture and audio readers."""

from contextlib import contextmanager
from pathlib import Path
import argparse
import hashlib
import json
import os
import select
import shutil
import subprocess
import tempfile

from keynote_fixture import create, run


@contextmanager
def watch(driver, project, frame=325):
    with subprocess.Popen([driver, project, str(frame)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True) as process:
        def display(layout="Portrait"):
            process.stdin.write(layout + "\n")
            process.stdin.flush()
            assert select.select([process.stdout], [], [], 30)[0], "no observation from review driver"
            return json.loads(process.stdout.readline())

        try:
            yield display
            process.stdin.close()
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=5)


def observe(driver, project, layout="Portrait"):
    with watch(driver, project) as display:
        return display(layout)


def save(path, value):
    path.write_text(json.dumps(value))


def verify(driver, root):
    original = root / "original"
    create(original, portrait=True)
    project = original / "subtitle-layouts.json"
    base = json.loads(project.read_text())
    with watch(driver, project) as display:
        portrait = display()
        landscape = display("Landscape")
        assert portrait["identity"] != landscape["identity"]
        assert display()["identity"] == portrait["identity"]
    moved = root / "portable"
    shutil.copytree(original, moved)
    reopened = moved / project.name
    assert observe(driver, reopened)["identity"] == portrait["identity"]

    upper = moved / "portrait-layout/upper.png"
    upper.write_bytes((upper.parent / "lower.png").read_bytes())
    art = observe(driver, reopened)
    assert art["revision"] == portrait["revision"] and art["identity"] != portrait["identity"]
    assert art["picture"] != portrait["picture"]
    assert observe(driver, reopened, "Landscape")["identity"] == landscape["identity"]
    upper.write_bytes((original / "portrait-layout/upper.png").read_bytes())

    # Clay scene fonts have no declared digest. Verify the bytes used by the
    # rasterizer even when the saved sequence and scene JSON have not changed.
    scene_path = upper.parent / "scene.json"
    scene = json.loads(scene_path.read_text())
    scene["font"] = "scene.ttf"
    scene["root"]["children"].append({"id": "label", "width": 500, "height": 80,
                                     "text": "Scene font", "overlay": {"x": 40, "y": 120, "z": 2}})
    save(scene_path, scene)
    scene_font = upper.parent / scene["font"]
    shutil.copyfile(moved / "DejaVuSans.ttf", scene_font)
    before_font = observe(driver, reopened)
    shutil.copyfile(Path(__file__).parent / "fonts/DejaVuSansMono.ttf", scene_font)
    after_font = observe(driver, reopened)
    assert before_font["revision"] == after_font["revision"]
    assert before_font["identity"] != after_font["identity"]
    assert before_font["picture"] != after_font["picture"]
    scene_path.write_bytes((original / "portrait-layout/scene.json").read_bytes())

    edited = json.loads(project.read_text())
    attachment = edited["subtitle_attachments"][0]
    attachment["caption_overrides"] = {"srt-1": {
        "sha256": attachment["sha256"], "text": "Revised caption", "hidden": False}}
    save(reopened, edited)
    override = observe(driver, reopened)
    assert override["revision"] == portrait["revision"] and override["identity"] != portrait["identity"]
    assert override["picture"] != portrait["picture"]

    source = moved / attachment["path"]
    data = source.read_bytes().replace(b"The slide stays whole.", b"Keep the entire slide.")
    source.write_bytes(data)
    source_edit = json.loads(project.read_text())
    source_edit["subtitle_attachments"][0]["sha256"] = hashlib.sha256(data).hexdigest()
    save(reopened, source_edit)
    captions = observe(driver, reopened)
    assert captions["identity"] != portrait["identity"] and captions["picture"] != portrait["picture"]
    source.write_bytes((original / source.name).read_bytes())

    edited = json.loads(project.read_text())
    edited["audio"]["master_gain"] = 0.25
    save(reopened, edited)
    mix = observe(driver, reopened)
    assert mix["identity"] != portrait["identity"] and mix["pcm"] != portrait["pcm"]
    save(reopened, base)

    revised = json.loads(project.read_text())
    revised["revision"] += 1
    revised["audio"]["master_gain"] = 0.25
    revised["titles"][0].update(text="Reloaded title", end={"num":17,"den":1})
    save(reopened, revised)
    with watch(driver, reopened) as display:
        loaded = display()
        assert loaded["revision"] == revised["revision"]
        assert loaded["identity"] != portrait["identity"]
        assert loaded["picture"] != portrait["picture"] and loaded["pcm"] != portrait["pcm"]
        reopened.write_text("{malformed")
        retained = display()
        assert all(retained[key] == loaded[key] for key in ("revision","identity","picture","pcm"))
        save(reopened, revised)
    save(reopened, base)

    # Keep the original inode pinned, replace only the pathname binding.
    slide = moved / "slide.mkv"
    pinned = moved / "shown.mkv"
    slide.rename(pinned)
    slide.symlink_to(pinned.name)
    alternate = moved / "alternate.mkv"
    run(["ffmpeg", "-v", "error", "-i", pinned, "-vf", "negate", "-fps_mode", "passthrough",
         "-c:v", "ffv1", "-threads", "1", "-output_ts_offset", "5762", alternate])
    with watch(driver, reopened) as display:
        first = display()
        assert first["identity"] == portrait["identity"]
        replacement = moved / "next.mkv"
        replacement.symlink_to(alternate.name)
        replacement.replace(slide)
        same = display()
        assert same["identity"] == first["identity"] and same["picture"] == first["picture"]
        new = observe(driver, reopened)
        assert new["revision"] == first["revision"] and new["identity"] != first["identity"]
        assert new["picture"] != first["picture"]

        # A same-size in-place change with the old mtime is still uncertain.
        before = pinned.stat()
        offset = pinned.read_bytes().index(b"Lavf")
        with pinned.open("r+b") as media:
            media.seek(offset)
            media.write(b"X")
        os.utime(pinned, ns=(before.st_atime_ns, before.st_mtime_ns))
        unknown = display()
        assert unknown["code"] == "changed_review_input" and "slide.mkv" in unknown["field"], unknown
        assert "reopen" in unknown["message"]

    # Unlinking the inode through a regular-file replacement also changes its
    # ctime. That change alone cannot rule out an intervening in-place write.
    plain = moved / "plain.mkv"
    shutil.copyfile(original / "slide.mkv", plain)
    plain.replace(slide)
    with watch(driver, reopened) as display:
        assert display()["identity"] == portrait["identity"]
        alternate.replace(slide)
        assert display()["code"] == "changed_review_input"


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("driver", type=Path)
    parser.add_argument("--long-project", type=Path)
    args = parser.parse_args()
    if args.long_project:
        print(json.dumps(observe(args.driver, args.long_project), indent=2))
    else:
        with tempfile.TemporaryDirectory(prefix="freej-review-identity-") as directory:
            verify(args.driver, Path(directory))
            from test_geometry_cues import check_cue_identity
            check_cue_identity(args.driver,Path(directory),watch)
            from layout_identity import check_layout_identity
            check_layout_identity(args.driver.parent.parent/'src/freej',Path(directory)/'layout-identity')
            from delivery_snapshot import check_delivery_snapshot
            check_delivery_snapshot(args.driver.parent.parent/'src/freej',args.driver.parent/'editor-delivery-snapshot-driver',Path(directory)/'delivery-snapshot')
