"""Isolated frei0r input, post-filter masking, alpha conversion, and rollback."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


SCRIPT = """
const width = 79, height = 57;
const layer = new VectorLayer(width, height);
const blur = {plugin: "builtin:IIRblur", controls: {p1: 0.3, p2: 0, p3: false}, tint: 0x4488ffff};
const pixel = (x, y, alpha = "premultiplied") => {
    const frame = layer.rgba(alpha);
    const pos = (y * width + x) * 4;
    return Array.from(frame.pixels.slice(pos, pos + 4));
};

function check(value, message) { if (!value) throw Error(message); }
function expected(x, y, want) {
    const got = pixel(x, y).join();
    check(got === want, `pixel ${x},${y}: ${got} expected ${want}`);
}

layer.clear(0x20b060ff);
const original = layer.rgba("premultiplied").pixels.join();
function rollback(options, callback, reason) {
    let rejected = false;
    try {
        layer.draw(g => {
            g.clear();
            try { g.effectGroup(options, callback(g)); }
            catch (error) { check(error instanceof Error, "invalid error"); }
            g.fillRect(0, 0, 5, 5);
        });
    } catch (error) { rejected = error instanceof Error; }
    check(rejected, "should reject " + reason);
    check(layer.rgba("premultiplied").pixels.join() === original, "published failed " + reason);
}
rollback({plugin: "builtin:missing-vector-filter"}, () => h => h.fillRect(0, 0, 3, 3), "missing filter");
rollback({...blur, padding: 1.5}, () => () => {}, "fractional padding");
rollback(blur, () => async h => h.fillRect(3, 3, 3, 3), "async drawing");
rollback(blur, () => h => { h.fillRect(0, 0, 3, 3); throw Error("petal failed"); }, "thrown drawing");
rollback(blur, parent => () => parent.fillRect(1, 1, 4, 4), "parent drawing inside group");
rollback(blur, () => h => { try { h.effectGroup(blur, () => {}); } catch (_) {} }, "nested effect");
rollback(blur, () => h => h.save(), "unbalanced scoped state");
if (!REQUIRE_BUNDLED) {
    echo("VECTOR EFFECT GROUPS ROLLBACK");
    quit();
} else {
    rollback({...blur, controls: {p20: 1}}, () => () => {}, "invalid stable control");
    rollback({...blur, mask: () => { throw Error("mask failed"); }}, () => () => {}, "thrown mask");

    let escaped;
    function petal(h) {
        escaped = h;
        check(pixel(0, 0).join() === "32,176,96,255", "readback exposed a partial frame");
        h.color(0xffffffff);
        h.fillRect(20, 20, 14, 4);
    }
    const haloOnly = new VectorLayer(width, height);
    layer.draw(g => {
        g.clear();
        g.color(0x20b060ff);
        g.fillRect(0, 0, 5, 5);
        g.effectGroup({...blur, opacity: 0.7}, petal);
        g.color(0xff8000ff);
        g.fillRect(20, 20, 14, 4);
    });
    try { escaped.clear(); throw "expired target was writable"; }
    catch (error) { check(error instanceof Error, "unexpected expired target result"); }
    haloOnly.draw(g => {
        g.clear();
        g.effectGroup({...blur, opacity: 0.7}, h => h.fillRect(20, 20, 14, 4));
    });
    const outside = pixel(26, 16);
    const lone = haloOnly.rgba("premultiplied").pixels;
    check(outside[3] > 4 && outside[2] === outside[3], "blur did not spread tinted coverage: " + outside);
    check(outside.join() === lone.slice((16 * width + 26) * 4, (16 * width + 27) * 4).join(),
          "sharp core or previous marks changed the halo");
    expected(0, 0, "32,176,96,255");
    expected(22, 21, "255,128,0,255");

    // Parent transform and padded translation stay aligned. A mask confines
    // the result while preserving the original halo where it applies.
    layer.draw(g => {
        g.clear();
        g.translate(5, 2);
        g.effectGroup({...blur, opacity: 0.7, mask: m => {
            m.color(0xffffffff);
            m.fillRect(26, 0, 20, 48);
        }}, h => {
            h.color(0xffffffff);
            h.fillRect(20, 20, 14, 4);
        });
    });
    expected(30, 18, "0,0,0,0");
    expected(31, 18, outside.join());

    // Zero blur is a byte-for-byte filter input copy. Straight color and
    // group opacity must associate exactly once before Cairo composites it.
    layer.draw(g => {
        g.clear();
        g.beginGroup();
        g.effectGroup({plugin: blur.plugin, controls: {p1: 0}, opacity: 0.5}, h => {
            h.color(0x80402080);
            h.fillRect(7, 9, 6, 8);
        });
        g.endGroup();
    });
    expected(8, 10, "32,16,8,64");
    expected(26, 16, "0,0,0,0");

    layer.draw(g => {
        g.clear();
        g.effectGroup({...blur, padding: 16}, h => {
            h.color(0xffffffff);
            h.fillRect(-6, 24, 4, 9);
        });
    });
    check(pixel(0, 28)[3] > 0, "the padded source discarded off-canvas ink");
    expected(26, 21, "0,0,0,0");

    layer.draw(g => {
        g.clear();
        g.effectGroup({...blur, padding: 16}, () => {});
    });
    check(!layer.rgba("premultiplied").pixels.some(x => x !== 0), "reused input surface retained old marks");
    // Two groups in one draw reuse scratch without clearing the destination.
    layer.clear(0);
    layer.fillRect(1, 1, 2, 2);
    layer.draw(g => {
        const identity = {plugin: blur.plugin, controls: {p1: 0}};
        g.effectGroup({...identity, tint: 0xff0000ff}, h => h.fillRect(10, 10, 8, 8));
        g.save();
        g.rect(21, 10, 4, 8);
        g.clip();
        g.effectGroup({...identity, tint: 0x00ff00ff}, h => h.fillRect(20, 10, 8, 8));
        g.restore();
    });
    expected(1, 1, "0,0,0,255");
    expected(10, 10, "255,0,0,255");
    expected(22, 10, "0,255,0,255");
    expected(26, 10, "0,0,0,0");

    echo("VECTOR EFFECT GROUPS PIXELS");
    quit();
}
"""


if __name__ == "__main__":
    driver = Path(sys.argv[1]).resolve()
    bundled = sys.argv[2] == "ON"
    with tempfile.TemporaryDirectory(prefix="vector-effects-") as directory:
        root = Path(directory)
        script = root / "groups.js"
        script.write_text(SCRIPT.replace("REQUIRE_BUNDLED", "true" if bundled else "false"))
        env = dict(os.environ, HOME=directory, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
        completed = subprocess.run([driver, "sample-frame", script, root / "screen.bgra"], cwd=root,
                                   env=env, capture_output=True, timeout=30)
        assert completed.returncode == 0, (completed.stdout[-4000:], completed.stderr[-4000:])
        if b"VECTOR EFFECT GROUPS PIXELS" in completed.stdout:
            print("PASS isolated IIR blur, output mask, alpha, padding, reuse and atomic rollback")
        else:
            assert not bundled and b"VECTOR EFFECT GROUPS ROLLBACK" in completed.stdout, completed.stdout[-1000:]
            print("PASS atomic rollback on host without bundled IIRblur")
