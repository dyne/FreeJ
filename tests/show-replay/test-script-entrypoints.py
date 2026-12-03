#!/usr/bin/env python3
"""Bounded CLI loader and callback checks using the real FreeJ host."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run_case(root, freej, name, files, script, expected_status, markers, diagnostics=()):
    work = root / name
    work.mkdir()
    home = work / "home"
    home.mkdir()
    for path, content in files.items():
        target = work / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content + "\n")
    env = dict(os.environ, HOME=str(home), SDL_VIDEODRIVER="dummy")
    result = subprocess.run([freej, "-c", "-D", "1", "-s", "80x60", "-j", script],
                            cwd=work, env=env, capture_output=True, text=True, timeout=5)
    output = result.stdout + result.stderr
    actual = [line for line in result.stdout.splitlines() if line.startswith("entry:")]
    if result.returncode != expected_status or actual != markers or any(text not in output for text in diagnostics):
        raise AssertionError(f"{name}: exit {result.returncode}, markers {actual!r}\n{output}")
    print(f"PASS cli-{name}: exit={result.returncode} markers={len(actual)} diagnostics={len(diagnostics)}", flush=True)


def main():
    freej = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix="freej-script-cli-") as temporary:
        root = Path(temporary)
        run_case(root, freej, "relative-include", {
            "nested/main.js": '''echo("entry:begin");
include("helper.js");
if (token !== 41) throw Error("include scope");
echo("entry:loaded"); quit(); echo("entry:quit-returned");''',
            "helper.js": 'var token=41; echo("entry:include-root");',
            "nested/helper.js": 'throw Error("include unexpectedly used script directory");',
        }, "nested/main.js", 1, ["entry:begin", "entry:include-root", "entry:loaded", "entry:quit-returned"])
        run_case(root, freej, "recoverable-errors", {
            "main.js": '''echo("entry:begin");
include("broken.js"); echo("entry:after-syntax");
include("missing.js"); echo("entry:after-missing");
try { use("missing-use.js"); } catch (error) { echo("entry:use-caught"); }
var layer=new GeometryLayer(4,3);
if (layer.w !== 4 || layer.h !== 3) throw Error("valid operation failed");
echo("entry:valid-after-errors"); quit();''',
            "broken.js": "var = ;",
        }, "main.js", 1, ["entry:begin", "entry:after-syntax", "entry:after-missing",
                           "entry:use-caught", "entry:valid-after-errors"],
                 ["JS include('broken.js') failed", "broken.js", "included file missing.js not found", "missing-use.js"])
        # Preserve the current CLI convention without treating status zero as
        # sufficient evidence: the missing-file diagnostics are mandatory.
        run_case(root, freej, "missing-file", {}, "absent.js", 0, [],
                 ["can't open JS file 'absent.js'", "missing script, fatal error."])
        run_case(root, freej, "reset-callback", {
            "main.js": '''var trigger=new TriggerController();
trigger.frame=function() {
    echo("entry:callback-before-reset");
    if (reset() !== true) throw Error("reset return value");
    echo("entry:callback-after-reset"); quit();
    echo("entry:callback-after-quit"); return true;
};
register_controller(trigger); echo("entry:show-loaded");''',
        }, "main.js", 1, ["entry:show-loaded", "entry:callback-before-reset",
                           "entry:callback-after-reset", "entry:callback-after-quit"], ["FreeJ engine reset"])
        run_case(root, freej, "callback-recovery", {
            "main.js": '''var count=0; var trigger=new TriggerController();
trigger.frame=function() {
    ++count;
    if (count === 1) { echo("entry:callback-error"); throw Error("callback deliberate"); }
    echo("entry:callback-recovered " + count); quit(); return true;
};
register_controller(trigger); echo("entry:show-loaded");''',
        }, "main.js", 1, ["entry:show-loaded", "entry:callback-error", "entry:callback-recovered 2"],
                 ["callback deliberate", "trigger call frame() failed"])
    print("PASS cli-entrypoints: 5 executed, 0 failed, 0 skipped", flush=True)


if __name__ == "__main__":
    main()
