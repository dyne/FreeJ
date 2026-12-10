"""Live TextLayer caption timing, styled pixels, seeking, and isolation."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


SCRIPT = """
function check(ok, label) { if (!ok) throw Error(label); }
function rejects(fn, label) {
    try { fn(); }
    catch (e) { check(e instanceof Error, label); return; }
    throw Error("accepted " + label);
}
const layer = new TextLayer();
check(layer.font(FIXTURE), "open caption font");
layer.size(30);
check(add_layer(layer), "attach caption layer");
layer.set_blit("SRCALPHA");
layer.start();
rejects(() => layer.captionAt(0), "sample without caption");

const words = [
    {text: "CAFÉ", begin: {num: 1, den: 1}, end: 1.55},
    {text: "NOW!", begin: 1.7, end: {num: 5, den: 2}},
];
const RED = 0xffff301a, WHITE = 0xffffffff, GREEN = 0xff1aff40;
const BLUE = 0xff0020e0, GOLD = 0xffffd000;
const style = {width: 280, outline: 0, color: 0xffffffff, gap: 20,
               spokenColor: 0x1aff40ff,
               highlight: {color: 0xff301aff, scale: 1}};
function waitFrame(predicate, label) {
    const until = Date.now() + 3000;
    do {
        try {
            const frame = picture_sample(layer, 0);
            if (predicate(frame)) return frame;
        } catch (e) {
            if (!String(e).includes("no published frame")) throw e;
        }
        run(0);
    } while (Date.now() < until);
    throw Error("worker did not publish " + label);
}
function box(frame, color) {
    let count = 0, left = frame.width, right = -1;
    frame.pixels.forEach((value, i) => {
        if ((value >>> 0) === color) {
            const x = i % frame.width;
            count++;
            left = Math.min(left, x); right = Math.max(right, x);
        }
    });
    return {count, left, right, width: right - left + 1};
}
function same(a, b) { return a.width === b.width && a.height === b.height &&
    a.pixels.every((p, i) => p === b.pixels[i]); }
function show(t, index, predicate, label) {
    check(layer.captionAt(t) === index, label + " active word");
    return waitFrame(predicate, label);
}
const [width, height] = layer.setCaption(words, style);
check(width === 280 && height > 30, "caption geometry");
const first = show({num: 1, den: 1}, 0, f => box(f, RED).count > 0, "word 0");
check(first.width === width && first.height === height, "raster has declared size");
check(box(first, RED).right < box(first, WHITE).left, "only the first word is red");
check(first.pixels.some(p => (p >>> 24) > 0 && (p >>> 24) < 255), "straight-alpha glyph antialiasing");
show(1.55, -1, f => box(f, GREEN).count > 0 && box(f, RED).count === 0, "gap");
show(1.7, 1, f => box(f, RED).left > box(f, GREEN).right && box(f, GREEN).count > 0, "word 1");
show(2.5, -1, f => f.pixels.every(p => p === 0), "end of cue");
show(1, 0, f => same(f, first), "seek reproduces word 0");
show(0.9, -1, f => f.pixels.every(p => p === 0), "before cue");

rejects(() => layer.setCaption([words[0], {...words[1], begin: 1.1}], style), "overlapping cues");
rejects(() => layer.setCaption([{text: "wrong", begin: 1, end: 1}], style), "empty interval");
rejects(() => layer.setCaption(words, {...style, width: 10}), "impossible width");
rejects(() => layer.setCaption(words, {...style, highlight: {effect: {plugin: "builtin:missing-caption-filter"}}}),
        "unknown filter");
rejects(() => layer.captionAt({num: 1, den: 0}), "zero denominator");
show(1, 0, f => same(f, first), "rejected caption and time preserve the earlier cue");

const badgeStyle = {...style, highlight: {...style.highlight,
    background: 0x0020e0ff, underline: 0xffd000ff, padding: 5, radius: 5, scale: 1.5, duration: 0.4}};
layer.setCaption(words, badgeStyle);
const rest = show(1, 0, f => box(f, BLUE).count > 0 && box(f, GOLD).count > 0, "badge and underline");
const restRed = box(rest, RED), restWhite = box(rest, WHITE);
const pop = show(1.2, 0, f => box(f, RED).width > restRed.width, "pop at midpoint");
check(pop.width === rest.width && pop.height === rest.height, "pop must preserve canvas");
check(box(pop, WHITE).left === restWhite.left && box(pop, WHITE).right === restWhite.right,
      "neighboring word moved during pop");
layer.setCaption(words, {...style, outline: 3, outlineColor: 0x221133ff});
show(1, 0, f => box(f, 0xff221133).count > 20 && box(f, RED).count > 0, "custom outline");

const wrapped = layer.setCaption([words[0], {...words[1], breakBefore: true}], style);
check(wrapped[1] > height, "manual line break");
show(1.7, 1, f => f.height === wrapped[1] && box(f, RED).count > 0, "line break publishes");

try {
    const rtlWords = [{...words[0], text: "שלום"}, {...words[1], text: "עולם!"}];
    const rtl = layer.setCaption(rtlWords, {...style, direction: "rtl"});
    check(rtl[0] === width, "RTL caption has the same width");
    show(1, 0, f => f.height === rtl[1] && box(f, RED).left > box(f, WHITE).right &&
                    box(f, WHITE).count > 0, "right-to-left reading order");
    echo("TEXT CAPTION RTL PASSED");
} catch (e) {
    if (!String(e).includes("right-to-left shaping requires HarfBuzz")) throw e;
    echo("TEXT CAPTION RTL UNAVAILABLE");
}

if (BUNDLED) {
    // A blurred tinted alpha mask grows beyond the active glyphs. The other
    // word stays white and outside the filter's input.
    layer.setCaption(words, {...style, highlight: {...style.highlight,
        effect: {plugin: "builtin:IIRblur", controls: {p1: 0.3, p2: 0, p3: false},
                 tint: 0x0080ffff, padding: 18}}});
    const halo = show(1.15, 0, f => box(f, RED).left < box(f, WHITE).left &&
        f.pixels.some(p => (p & 0x00ffffff) === 0x0080ff), "isolated word halo");
    check(box(halo, RED).count === box(first, RED).count, "filter changed sharp core");
    check(box(halo, WHITE).count === box(first, WHITE).count, "filter changed other word");
    layer.setCaption(words, {...style, highlight: {...style.highlight,
        effect: {plugin: "builtin:invert0r", placement: "replace"}}});
    show(1.15, 0, f => box(f, 0xff00cfe5).count > 0 &&
                       box(f, RED).count === 0 && box(f, WHITE).count > 0, "filter replaces active ink");
}

layer.setCaption(words, style);
show(1, 0, f => same(f, first), "restore caption");
layer.print("Legacy");
waitFrame(f => f.width !== width && f.pixels.some(p => p !== 0), "legacy print");
show(1, 0, f => same(f, first), "same caption time after print");
echo("TEXT CAPTION PASSED");
quit();
"""


if __name__ == "__main__":
    driver, fixture = (Path(arg).resolve() for arg in sys.argv[1:3])
    with tempfile.TemporaryDirectory(prefix="freej-caption-") as directory:
        root = Path(directory)
        script = root / "caption.js"
        script.write_text(SCRIPT.replace("FIXTURE", json.dumps(str(fixture)))
                          .replace("BUNDLED", "true" if sys.argv[3] == "ON" else "false"))
        env = dict(os.environ, HOME=directory, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
        result = subprocess.run([driver, "sample-frame", script, root / "screen.bgra"], cwd=root,
                                env=env, capture_output=True, timeout=30)
        assert result.returncode == 0 and b"TEXT CAPTION PASSED" in result.stdout, (
            result.stdout[-3000:], result.stderr[-4000:])
        print("PASS styled timed captions, cached seeking, line breaks, and legacy print")
        if b"TEXT CAPTION RTL PASSED" in result.stdout:
            print("PASS right-to-left shaping and reading order")
        else:
            assert b"TEXT CAPTION RTL UNAVAILABLE" in result.stdout
            print("RTL capability rejection verified on SDL_ttf without HarfBuzz")
        if sys.argv[3] == "ON":
            print("PASS isolated active-word filter tint and replacement")
