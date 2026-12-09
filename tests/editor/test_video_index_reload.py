#!/usr/bin/env python3
"""Immutable reload reuse, bounded retention and actual transactional player."""
from contextlib import contextmanager
import copy
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_play import await_title, capture_window, key, playback_environment, rgb_pixel, x11, xlib
from test_play_startup import counters


def main():
    build, driver, cli = map(Path, sys.argv[1:])
    count = 0

    def passed(name):
        nonlocal count
        count += 1
        print("PASS " + name, flush=True)

    def observation(label, value):
        print("RELOAD_OBSERVATION " + json.dumps(dict(label=label, **value), sort_keys=True), flush=True)

    with tempfile.TemporaryDirectory(prefix="edit-video-index-reload-", dir=build / "tests") as scratch:
        root = Path(scratch)
        env = dict(os.environ, XDG_CACHE_HOME=str(root / "cache"), HOME=str(root / "home"))
        cache = dict(line.split("=", 1) for line in (build / "CMakeCache.txt").read_text().splitlines()
                     if "=" in line and not line.startswith(("#", "//")))
        if cache["FREEJ_FREI0R_BACKEND_RESOLVED:INTERNAL"] == "DIRECTORY":
            sdk = Path(cache["pkgcfg_lib_SDL_SDL3:FILEPATH"]).parents[3]
            plugins = root / "home/.freej/plugins"
            plugins.mkdir(parents=True)
            shutil.copyfile(sdk / "effects/modules/invert0r.so", plugins / "invert0r.so")
        catalog = subprocess.run([str(cli), "edit", "capabilities", "--json"], env=env,
                                 capture_output=True, timeout=15, check=True)
        invert_id = next(effect["id"] for effect in json.loads(catalog.stdout)["effects"]
                         if effect["display_name"].lower() == "invert0r")
        encoder = shutil.which("ffmpeg")
        assert encoder
        for name, inverted in (("source", False), ("other", True)):
            raw = root / (name + ".rgb")
            raw.write_bytes(b"".join(bytes((200 - n, 40, n + 10) if inverted else (n + 10, 70, 200 - n)) * (32 * 24)
                                     for n in range(30)))
            tool_env = env.copy()
            tool_env.pop("LD_LIBRARY_PATH", None)
            encoded = subprocess.run([encoder, "-v", "error", "-nostdin", "-f", "rawvideo", "-pixel_format", "rgb24",
                                      "-video_size", "32x24", "-framerate", "25", "-i", str(raw), "-c:v", "rawvideo",
                                      "-threads", "1", str(root / (name + ".mov"))], env=tool_env, capture_output=True, timeout=30)
            assert encoded.returncode == 0, encoded.stderr
        movie, other = root / "source.mov", root / "other.mov"
        original_bytes, other_bytes = movie.read_bytes(), other.read_bytes()
        assert len(original_bytes) == len(other_bytes)
        font = root / "DejaVuSans.ttf"
        shutil.copyfile(Path(__file__).parent / "fonts/DejaVuSans.ttf", font)

        def q(n, d=1):
            return {"num": n, "den": d}

        title = {"id": "heading", "text": "First", "begin": q(0), "end": q(3, 5),
                 "font": {"path": font.name, "sha256": hashlib.sha256(font.read_bytes()).hexdigest()},
                 "size": 10, "wrap_width": 60, "align": "left", "padding": 0,
                 "foreground": "#ffffffff", "background": "#00000000", "outline": {"width": 0, "color": "#00000000"},
                 "safe": dict.fromkeys(("left", "right", "top", "bottom"), 0),
                 "transform": {"x": 1, "y": 1, "scale": q(1), "rotation": 0}}
        base = {"format": "freej-edit", "version": 2, "id": "IndexReload", "revision": 1,
                "assets": [{"id": "source", "path": movie.name}], "tracks": [{"id": "video", "kind": "video"}],
                "clips": [{"id": "picture", "asset": "source", "track": "video", "stream": 0, "at": q(0),
                           "range": {"unit": "frames", "start": 0, "end": 30}, "fade_in": q(0), "fade_out": q(0),
                           "transform": {"fit": "fit", "rotation": 0, "crop": None}}],
                "canvas": {"width": 64, "height": 48}, "cadence": q(25), "audio": {"sample_rate": 48000, "channels": 1},
                "titles": [title]}
        project = root / "project.json"

        def save(doc):
            project.write_text(json.dumps(doc))

        def receive(process):
            assert select.select([process.stdout], [], [], 15)[0], "session observation did not arrive"
            line = process.stdout.readline()
            assert line, ("session exited before observation", process.poll(), (root / "session.stderr").read_text())
            value = json.loads(line)
            observation("session", value)
            return value

        def fresh():
            result = subprocess.run([str(driver), "project", str(project)], env=env, capture_output=True, timeout=15)
            assert result.returncode == 0, result.stderr
            value = json.loads(result.stdout)
            observation("fresh", {key: value[key] for key in ("source_digest", "stats", "pictures")})
            return value

        @contextmanager
        def session():
            with (root / "session.stderr").open("wb") as stderr, subprocess.Popen(
                    [str(driver), "session", str(project)], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                    stderr=stderr, text=True) as process:
                try:
                    yield process
                    process.stdin.close()
                    assert process.wait(timeout=5) == 0
                finally:
                    if process.poll() is None:
                        process.kill()
                    process.wait(timeout=5)

        def act(process, action="reload"):
            process.stdin.write(action + "\n")
            process.stdin.flush()
            return receive(process)

        def reused(value, original_id):
            assert value["ok"] and value["index_id"] == original_id
            assert value["stats"]["memory_hits"] == 1 and value["stats"]["disk_hits"] == 0
            assert value["stats"]["scan_frames"] == 0 and value["stats"]["builds"] == 0
            assert value["stats"]["hash_bytes"] == 2 * len(original_bytes)
            assert value["retained_indexes"] == value["live_seen_indexes"] == 1

        edited = copy.deepcopy(base)
        save(edited)
        with session() as process:
            initial = receive(process)
            assert initial["stats"]["scan_frames"] == 30 and initial["stats"]["builds"] == 1
            assert initial["stats"]["hash_bytes"] == 2 * len(original_bytes)
            identity = initial["index_id"]
            edited["revision"] = 2
            edited["titles"][0]["text"] = "Second"
            save(edited)
            text = act(process)
            reused(text, identity)
            assert text["picture"] != initial["picture"]
            cold_text = fresh()
            assert cold_text["stats"]["disk_hits"] == 1 and cold_text["stats"]["memory_hits"] == 0
            assert cold_text["stats"]["scan_frames"] == 0
            assert cold_text["pictures"][0]["pixels_sha256"] == text["picture"]
            passed("title-only reload retains the same immutable object; fresh process after title edit uses disk; matching composed picture")

            # Memory is the first tier even when the persistent copy is corrupt.
            Path(cold_text["entry"]).write_bytes(b"corrupt disk entry")
            for label, change in (
                    ("trim", lambda doc: doc["clips"][0].update(range={"unit": "frames", "start": 5, "end": 25})),
                    ("effect", lambda doc: doc["clips"][0].update(effects=[{"id": "invert", "plugin": invert_id, "bypass": False, "parameters": {}}])),
                    ("layout", lambda doc: doc.update(canvas={"width": 96, "height": 64}))):
                edited["revision"] += 1
                change(edited)
                save(edited)
                reused(act(process), identity)
                passed(f"same-source {label} edit is a verified memory hit before corrupt disk, zero scans and separately measured full hashes")

            before = movie.stat()
            pending = root / "replacement.mov"
            pending.write_bytes(other_bytes)
            os.utime(pending, ns=(before.st_atime_ns, before.st_mtime_ns))
            pending.replace(movie)
            edited["revision"] += 1
            save(edited)
            replacement = act(process)
            assert replacement["ok"] and replacement["source_digest"] != initial["source_digest"]
            assert replacement["index_id"] != identity and replacement["stats"]["memory_hits"] == 0
            assert replacement["stats"]["disk_hits"] == 0 and replacement["stats"]["scan_frames"] == 30
            assert replacement["retained_indexes"] == replacement["live_seen_indexes"] == 1
            passed("same-path same-size/restored-mtime replacement rescans; successful swap releases the old immutable index")

            old_seek = act(process, "seek 1")
            invalid = copy.deepcopy(edited)
            third = root / "third.mov"
            third.write_bytes(original_bytes)
            invalid["assets"][0]["path"] = third.name
            invalid["clips"][0]["effects"][0]["plugin"] = "builtin:freej-index-missing"
            invalid["revision"] += 1
            save(invalid)
            failure = act(process)
            assert not failure["ok"] and failure["revision"] == edited["revision"]
            assert failure["index_id"] == replacement["index_id"] and failure["stats"]["scan_frames"] == 30
            assert failure["retained_indexes"] == failure["live_seen_indexes"] == 1
            retained_seek = act(process, "seek 1")
            assert retained_seek["picture"] == old_seek["picture"] and retained_seek["stats"]["scan_frames"] == 0
            passed("late invalid reload stages another source then discards it; original open handles/index and seek remain usable")
            # Only the current source survives each subsequent successful swap.
            invalid["clips"][0]["effects"][0]["plugin"] = invert_id
            save(invalid)
            recovered = act(process)
            assert recovered["ok"] and recovered["stats"]["disk_hits"] == 1
            assert recovered["retained_indexes"] == recovered["live_seen_indexes"] == 1
            passed("successful recovery keeps only active media instead of retaining index history")
            multiple = copy.deepcopy(invalid)
            multiple["assets"].append({"id": "extra", "path": other.name})
            multiple["clips"].append(dict(copy.deepcopy(multiple["clips"][0]), id="second-picture", asset="extra", at=q(1), effects=[]))
            save(multiple)
            two = act(process)
            assert two["ok"] and two["retained_indexes"] == two["live_seen_indexes"] == 2
            save(invalid)
            pruned = act(process)
            assert pruned["ok"] and pruned["retained_indexes"] == pruned["live_seen_indexes"] == 1
            assert pruned["index_id"] == recovered["index_id"] and pruned["stats"]["memory_hits"] == 1
            passed("active two-source collection shrinks back to one; removed media's last immutable payload owner is released")

        movie.write_bytes(original_bytes)
        save(base)
        with x11(root, os.environ.copy()) as name:
            display = xlib["Display"](name)
            try:
                for verb in ("play", "preview"):
                    edited = copy.deepcopy(base)
                    edited["titles"] = []
                    # Keep the picture sample above the normal reload-status
                    # strip instead of sampling that UI on a tiny window.
                    edited["canvas"] = {"width": 320, "height": 240}
                    save(edited)
                    command = [str(cli), "edit", verb, str(project)] + (["--screen"] if verb == "preview" else [])
                    command += ["--pause-at", "00:00:00", "--timings", "--json"]
                    screen_env = dict(playback_environment(name, os.devnull), HOME=env["HOME"],
                                      XDG_CACHE_HOME=str(root / (verb + "-cache")))
                    log = root / (verb + ".stderr")
                    with log.open("wb") as stderr, subprocess.Popen(command, env=screen_env, stdout=subprocess.PIPE, stderr=stderr) as player:
                        try:
                            window = await_title(display, player, "Sequence 00:00:00.000", "Paused")
                            def row(prefix, wanted):
                                deadline = time.monotonic() + 15
                                while time.monotonic() < deadline:
                                    rows = counters(log.read_text(), prefix)
                                    if len(rows) >= wanted:
                                        observation(verb + "/" + prefix, rows[-1])
                                        return rows[-1]
                                    assert player.poll() is None, log.read_text()
                                    time.sleep(.005)
                                raise AssertionError(log.read_text())
                            first = row("first_picture_ms=", 1)
                            assert first["startup_index_builds"] == 1 and first["startup_index_memory_hits"] == 0
                            for revision, label in enumerate(("title", "trim", "effect", "layout"), 2):
                                edited["revision"] = revision
                                if label == "title":
                                    edited["titles"] = [copy.deepcopy(title)]
                                elif label == "trim":
                                    edited["clips"][0]["range"] = {"unit": "frames", "start": 5, "end": 25}
                                elif label == "effect":
                                    edited["clips"][0]["effects"] = [{"id": "invert", "plugin": invert_id, "bypass": False, "parameters": {}}]
                                else:
                                    edited["canvas"] = {"width": 384, "height": 256}
                                save(edited)
                                key(display, window, ord("r"))
                                await_title(display, player, f"Reloaded revision {revision}")
                                result = row("reload_index_result ", revision - 1)
                                assert result["committed"] == 1 and result["active_indexes"] == 1
                                assert result["memory_hits"] == 1 and result["disk_hits"] == result["scan_frames"] == 0
                                assert result["hash_bytes"] == 0
                            bad = copy.deepcopy(edited)
                            bad["assets"][0]["path"] = other.name
                            bad["clips"][0]["effects"][0]["plugin"] = "builtin:freej-index-missing"
                            bad["revision"] = 6
                            save(bad)
                            key(display, window, ord("r"))
                            await_title(display, player, "Reload failed:", "Loaded revision 5")
                            failed = row("reload_index_result ", 5)
                            # Screen preview needs only the new candidate's trim boundary before rejecting its effect.
                            assert failed["committed"] == 0 and failed["active_indexes"] == 1
                            assert failed["scan_frames"] == (25 if verb == "preview" else 30)
                            key(display, window, 0xff53)
                            await_title(display, player, "Sequence 00:00:00.040", "Paused")
                            key(display, window, 0xff51)
                            await_title(display, player, "Sequence 00:00:00.000", "Paused")
                            rgb, width, height = capture_window(display, window, root / (verb + "-retained.png"))
                            pixel = rgb_pixel(rgb, width, width // 2, (height - 40) // 2)
                            assert pixel == (240, 185, 60), (pixel, width, height)
                            key(display, window, ord("q"))
                            assert player.wait(timeout=5) == 0
                        finally:
                            if player.poll() is None:
                                player.kill()
                            player.wait(timeout=5)
                    passed(f"actual {verb} player: four memory reloads, late staged-media failure, retained old picture plus step/back-seek and bounded active indexes")
            finally:
                display.x.XCloseDisplay(display.ptr)
    print(f"{count} video index reload cases passed")


if __name__ == "__main__":
    main()
