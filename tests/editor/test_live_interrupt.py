"""Ctrl-C shuts down FreeJ even while JavaScript owns the event loop."""
import os
import pty
from pathlib import Path
import select
import signal
import subprocess
import sys
import tempfile
import time


def interrupt(command, root, source):
    script = root / "show.js"
    script.write_text(source)
    log = root / "show.log"
    env = dict(os.environ, HOME=str(root), SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    # A terminal makes the script's readiness marker visible while it is still running.
    terminal, output = pty.openpty()
    try:
        with log.open("wb") as stream, subprocess.Popen(
                [str(part).replace("{show}", str(script)) for part in command],
                cwd=root, env=env, stdout=output, stderr=stream) as child:
            try:
                received = bytearray()
                deadline = time.monotonic() + 10
                while b"interrupt test ready" not in received:
                    remaining = max(0, deadline - time.monotonic())
                    readable, _, _ = select.select([terminal], [], [], min(0.1, remaining))
                    if readable:
                        received.extend(os.read(terminal, 4096))
                    assert child.poll() is None and remaining > 0, (received, log.read_text())
                child.send_signal(signal.SIGINT)
                assert child.wait(timeout=5) == 130, log.read_text()
                assert b"FreeJ engine reset" in log.read_bytes(), log.read_text()
            finally:
                if child.poll() is None:
                    child.kill()
                    child.wait()
    finally:
        os.close(output)
        os.close(terminal)


if __name__ == "__main__":
    cli = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="freej-live-interrupt-") as directory:
        root = Path(directory)
        interrupt([cli, "edit", "preview", "--show", "{show}", "--screen"], root,
                  'echo("interrupt test ready"); while (true) {}\n')
        interrupt([cli, "-j", "{show}"], root, """
var trigger = new TriggerController();
trigger.frame = function () {
    echo("interrupt test ready");
    while (true) {}
};
register_controller(trigger);
""")
    print("PASS SIGINT cleanly interrupts both show startup and an active frame callback")
