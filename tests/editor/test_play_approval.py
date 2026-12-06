"""Exercise review approval through the actual window and native status query."""

import argparse
from contextlib import ExitStack
from datetime import datetime, timezone
import fcntl
import json
import os
from pathlib import Path
import resource
import signal
import tempfile
import time

from test_play import (LAYOUT_FOOTER, await_footer_focus, await_title, capture_window, create, edit_json, key,
                       owned, playback_environment, rgb_pixel, x11, xlib)


ENTER = 0xff0d
ESCAPE = 0xff1b
TAB = 0xff09
AT = "00:00:13"
PAUSED = "Sequence 00:00:13.000 | Slide source 01:36:10.000 | Paused"


def save(path, content):
    pending = path.with_suffix(".pending")
    pending.write_text(json.dumps(content) + "\n")
    pending.replace(path)
    return path.read_bytes()


def exercise(cli, root):
    fixture = root / "keynote"
    create(fixture, portrait=True)
    project = fixture / "subtitle-layouts.json"
    sidecar = project.with_name(project.name + ".notes.json")
    original = json.loads(project.read_bytes())
    old_revision = original["revision"]
    new_revision = old_revision + 1
    observations = []

    def status(artifact):
        state = edit_json(cli, "review-status", project)
        (root / f"{artifact}.json").write_text(json.dumps(state, indent=2) + "\n")
        return state

    def layout_status(state, layout):
        return next(entry for entry in state["layouts"] if entry["layout"] == layout)

    initial = status("r1-initial")
    assert initial["approvals"] == [] and not sidecar.exists()
    assert {row["status"] for row in initial["layouts"]} == {"pending"}

    with x11(root, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            def launch(stack, layout, case, *, write_fault=False):
                env = playback_environment(name, os.devnull)
                env.update(PATH="/no-runtime-tools", LC_ALL="C.UTF-8")
                command = [cli, "edit", "play", project, "--layout", layout, "--start", AT, "--pause-at", AT]
                options = {"preexec_fn": lambda: signal.signal(signal.SIGXFSZ, signal.SIG_IGN)} if write_fault else {}
                process = stack.enter_context(owned(command, root, env, case, **options))
                paused = f"{layout} | {PAUSED}"
                window = await_title(display, process, paused, exact=True)
                return process, window, paused

            def observed(view, parts, artifact=None):
                process, window, paused = view
                assert await_title(display, process, paused, *parts) == window
                if artifact:
                    observations.append({"artifact": artifact + ".png", "title": display.window_title(window)})
                    return capture_window(display, window, root / (artifact + ".png"))

            def begin(view, layout, revision, artifact=None):
                key(display, view[1], ord("a"))
                observed(view, (f"Approve {layout}", f"Revision {revision}", "Confirm approval"), artifact)

            def close(view):
                process, window, _ = view
                key(display, window, ord("q"))
                assert process.wait(timeout=5) == 0

            with ExitStack() as stack:
                portrait = launch(stack, "Portrait", "r1-player")
                rgb, width, height = capture_window(display, portrait[1], root / "approve-layout-action.png")
                assert rgb_pixel(rgb, width, width-171, height-LAYOUT_FOOTER+3) == (36,52,66)
                for right, y in ((209, 20), (126, 55), (172, 2)):
                    key(display, portrait[1], TAB)
                    await_footer_focus(display, portrait[1], right, y)
                key(display, portrait[1], ENTER)
                observed(portrait, ("Approve Portrait", f"Revision {old_revision}", "Confirm approval"), "r1-confirm")
                key(display, portrait[1], ESCAPE)
                assert await_title(display, portrait[0], portrait[2], exact=True) == portrait[1]
                assert not sidecar.exists()

                key(display, portrait[1], ord("n"))
                observed(portrait, ("Add note",))
                for letter in "move caption down":
                    key(display, portrait[1], ord(letter))
                key(display, portrait[1], ENTER)
                observed(portrait, ("Saved note-1",))
                v1 = json.loads(sidecar.read_bytes())
                assert v1["version"] == 1 and "approvals" not in v1

                # Another editor saves while the review window still displays R1.
                revised = dict(original, revision=new_revision)
                revised["audio"] = dict(original["audio"], master_gain=0.75)
                r2_bytes = save(project, revised)
                begin(portrait, "Portrait", old_revision)
                before = datetime.now(timezone.utc).replace(microsecond=0)
                key(display, portrait[1], ENTER)
                observed(portrait, ("Approved Portrait", f"Revision {old_revision}", "approval-1"), "r1-approved")
                close(portrait)
                state = status("r2-after-r1-approval")
                assert state["revision"]["number"] == new_revision
                assert {row["status"] for row in state["layouts"]} == {"pending"}
                assert layout_status(state, "Portrait")["earlier_approval_ids"] == ["approval-1"]
                assert layout_status(state, "Landscape")["earlier_approval_ids"] == []
                r1, = state["approvals"]
                assert r1["revision"] == initial["revision"] and r1["layout"] == "Portrait"
                assert r1["watched_sha256"] == layout_status(initial, "Portrait")["watched_sha256"]
                assert before <= datetime.fromisoformat(r1["approved_at"]) <= datetime.now(timezone.utc)
                assert json.loads(sidecar.read_bytes())["version"] == 2
                assert edit_json(cli, "notes", project)["notes"] == v1["notes"]
                assert project.read_bytes() == r2_bytes

            with ExitStack() as stack:
                portrait = launch(stack, "Portrait", "r2-portrait-player", write_fault=True)
                begin(portrait, "Portrait", new_revision)
                prior = sidecar.read_bytes()
                old_limit = resource.prlimit(portrait[0].pid, resource.RLIMIT_FSIZE)
                try:
                    # Permit one byte of the real write, then force EFBIG.
                    resource.prlimit(portrait[0].pid, resource.RLIMIT_FSIZE, (1, old_limit[1]))
                    key(display, portrait[1], ENTER)
                    observed(portrait, ("Approval failed", "write pending file"), "r2-failed-write")
                    assert sidecar.read_bytes() == prior and project.read_bytes() == r2_bytes
                    assert not list(fixture.glob(".*.freej-edit-*"))
                finally:
                    resource.prlimit(portrait[0].pid, resource.RLIMIT_FSIZE, old_limit)
                begin(portrait, "Portrait", new_revision)
                key(display, portrait[1], ENTER)
                observed(portrait, ("Approved Portrait", f"Revision {new_revision}", "approval-2"), "r2-portrait-approved")
                state = status("r2-portrait-only")
                assert layout_status(state, "Portrait")["approval_id"] == "approval-2"
                assert layout_status(state, "Landscape")["status"] == "pending"

                saved = sidecar.read_bytes()
                begin(portrait, "Portrait", new_revision)
                key(display, portrait[1], ENTER)
                observed(portrait, ("Already approved Portrait", "approval-2"), "r2-repeat")
                assert sidecar.read_bytes() == saved

                landscape = launch(stack, "Landscape", "r2-landscape-player")
                begin(landscape, "Landscape", new_revision)
                key(display, portrait[1], ord("n"))
                observed(portrait, ("Add note",))
                for letter in "another change":
                    key(display, portrait[1], ord(letter))
                lock = sidecar.with_name("." + sidecar.name + ".freej-lock")
                with lock.open("r+b") as guard:
                    fcntl.flock(guard, fcntl.LOCK_EX)
                    try:
                        key(display, portrait[1], ENTER)
                        key(display, landscape[1], ENTER)
                        deadline = time.monotonic() + 5
                        while time.monotonic() < deadline:
                            waiting = [Path(f"/proc/{view[0].pid}/wchan").read_text().strip()
                                       for view in (portrait, landscape)]
                            if all("lock" in state for state in waiting):
                                break
                            time.sleep(0.01)
                        else:
                            raise AssertionError(f"review writers did not reach their lock: {waiting}")
                        assert sidecar.read_bytes() == saved
                    finally:
                        fcntl.flock(guard, fcntl.LOCK_UN)
                observed(portrait, ("Saved note-2",))
                observed(landscape, ("Approved Landscape", f"Revision {new_revision}", "approval-3"), "r2-landscape-approved")
                close(landscape)
                state = status("r2-both-approved")
                assert [row["status"] for row in state["layouts"]] == ["approved", "approved"]
                assert [row["id"] for row in state["approvals"]] == ["approval-1", "approval-2", "approval-3"]
                assert state["approvals"][0] == r1
                assert all(row["revision"] == state["revision"] for row in state["approvals"][1:])
                notes = edit_json(cli, "notes", project)["notes"]
                assert notes[0] == v1["notes"][0] and notes[1]["text"] == "another change"
                assert project.read_bytes() == r2_bytes

                # In-place change after display, with the old file size and mtime.
                media = fixture / "slide.mkv"
                stat = media.stat()
                offset = media.read_bytes().index(b"Lavf")
                with media.open("r+b") as stream:
                    stream.seek(offset)
                    stream.write(b"X")
                os.utime(media, ns=(stat.st_atime_ns, stat.st_mtime_ns))
                saved = sidecar.read_bytes()
                begin(portrait, "Portrait", new_revision)
                key(display, portrait[1], ENTER)
                observed(portrait, ("Approval failed", "slide.mkv changed", "reopen"), "r2-input-changed")
                assert sidecar.read_bytes() == saved and project.read_bytes() == r2_bytes
                close(portrait)
                changed = status("r2-asset-changed")
                assert changed["revision"] == state["revision"]
                assert all(row["status"] == "pending" for row in changed["layouts"])
                assert changed["approvals"] == state["approvals"]

            newer = dict(revised, revision=new_revision + 1,
                         layouts=[revised["layouts"][0], dict(revised["layouts"][0], id="Review copy")])
            r3_bytes = save(project, newer)
            state = status("r3-fresh-layout")
            added = layout_status(state, "Review copy")
            assert added["status"] == "pending" and added["earlier_approval_ids"] == []
            assert all(row["layout"] != "Portrait" for row in state["layouts"])
            assert [row["id"] for row in state["approvals"]] == ["approval-1", "approval-2", "approval-3"]
            assert sidecar.read_bytes() == saved and project.read_bytes() == r3_bytes
        finally:
            display.x.XCloseDisplay(display.ptr)
    (root / "approval-window-observations.json").write_text(json.dumps(observations, indent=2) + "\n")
    print("PASS named approval confirmation, stale revision, independent layouts and repeat")
    print("PASS failed publish, concurrent note and approval, changed input and retained history")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("freej", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.evidence_dir:
        root = args.evidence_dir.resolve()
        root.mkdir()
        exercise(args.freej.resolve(), root)
    else:
        with tempfile.TemporaryDirectory(prefix="freej-approval-") as directory:
            exercise(args.freej.resolve(), Path(directory))
