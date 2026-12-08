# Title an edit and drive a filter from the soundtrack

## Filter A before the wipe or filter the finished output

Follow the [two-shot walkthrough](timeline.md#make-a-two-shot-wipe) first.
From `examples/transitions`, compare the shipped variants:

```sh
../../bin/freej edit validate filter-a.json --json
../../bin/freej edit swatch filter-a.json --frame 15 -o treated-a --json
../../bin/freej edit validate filter-output.json --json
../../bin/freej edit swatch filter-output.json --frame 15 -o treated-output --json
../../bin/freej edit render filter-a.json -o filter-a.mkv --json
../../bin/freej edit verify filter-a.json filter-a.mkv --target technical --json
../../bin/freej edit render filter-output.json -o filter-output.mkv --json
../../bin/freej edit verify filter-output.json filter-output.mkv --target technical --json
```

`filter-a.json` places `builtin:invert0r` in `shot-a.effects`; only A's input
is inverted before mixing. `filter-output.json` places it in the video track's
`effects`; the finished wipe is inverted, including B. The midpoint's left/right
RGB pixels are respectively `(63,223,239)/(16,64,224)` and
`(63,223,239)/(239,191,31)`. Their media, timing and wipe are identical.
In both cases the placement is `{id,plugin,bypass:false,parameters:{}}`;
Invert has no controls. For a parameterized filter use supported stable `pN`
IDs from capabilities, with `{value,interpolation,keys}` controls.

Clip chains run in listed order before transforms and mixers. Track chains
follow their composed track; `master_effects.before_titles` and
`master_effects.after_titles` surround titles. Legacy sequence `effects` run
last. Clip controls default to local time and can select `clock:"project"`;
track/master controls use project time. Check `scoped_effects` in `explain`
to confirm placement, clock and evaluated parameters. Reactions can target
globally unique scoped effect IDs as well as legacy IDs.

## Title and soundtrack recipe

Start with the three-second, 640×360 sequence from `Start from the media` in
the skill entry, or use `python3 "$SKILL/scripts/start_sequence.py" rough.json
--video interview.mov --video-stream 0 --audio interview.mov --audio-stream 1
--duration 3 --fps 25 --size 640 360` with a fresh project filename. Place a font
file named DejaVuSans.ttf beside rough.json. The interview example includes this
font and its notice. For other footage adjust the title interval and styling
to the canvas. Set PYTHONPATH to the skill's scripts directory when importing freej_edit.

The following Python recipe adds a timed title and a bass-driven grade. It resolves the installed Brightness filter and its numeric control by descriptor, pins the font bytes, and saves a distinct project in the same directory.

```python
import hashlib
import json
from pathlib import Path
from freej_edit import edit

project = json.loads(Path("rough.json").read_text())
effects = edit("capabilities")["effects"]
brightness, = [e for e in effects if e["display_name"] == "Brightness" and e["render_supported"]]
level, = [p for p in brightness["parameters"] if p["supported"] and p["type"] == "number"]
font = Path("DejaVuSans.ttf")
zero = {"num": 0, "den": 1}
one = {"num": 1, "den": 1}
project["titles"] = [{
    "id": "opening", "text": "River at dawn", "begin": zero, "end": one,
    "font": {"path": font.name, "sha256": hashlib.sha256(font.read_bytes()).hexdigest()},
    "size": 28, "wrap_width": 480, "align": "left", "padding": 4,
    "foreground": "#ffffffff", "background": "#000000b0",
    "outline": {"width": 0, "color": "#00000000"},
    "safe": {"left": 8, "top": 8, "right": 8, "bottom": 8},
    "transform": {"x": 20, "y": 25, "scale": one, "rotation": 0}
}]
project["effects"] = [{"id": "grade", "plugin": brightness["id"], "bypass": False,
                       "parameters": {}}]
project["audio_reactions"] = [{
    "id": "bass-grade", "target": {"kind": "effect", "id": "grade", "parameter": level["id"]},
    "tap": "pre:audio", "feature": "band:bass", "analysis": {"window": 1024, "hop": 256},
    "bias": 0.5, "gain": 1.0, "min": 0.5, "max": 0.8,
    "attack": {"num": 1, "den": 100}, "release": {"num": 1, "den": 8}
}]
project["revision"] += 1
with open("graded.json", "x") as output:
    json.dump(project, output, indent=2)
edit("validate", "graded.json")
```

If several filters share a display name, select by the provider and build identity reported by capabilities. Persist the selected stable ID. A missing filter on the installed profile requires another available effect or a different runtime. The static release has built-in effects. Effect canvases use multiples of eight within the reported limits.

## Choose a signal and check the response

1. Run `freej edit analyze rough.json --tap pre:audio --cache fft-cache --json > analysis.json`. Inspect the distribution of the chosen band and the timing of attacks. Use pre:music to follow a separate music track before ducking or master for the audible mix. Band names follow the analysis settings. The default bass band spans 20–250 Hz.
2. Select rms for sustained level, peak for excursions, onset_strength for attacks or band:NAME for spectral energy. Define custom bands with name, low_hz and high_hz in the analysis settings; use the same settings in the reaction. A larger FFT window improves frequency resolution and can anticipate changes by half a window. Hop controls temporal spacing. Increase hop or shorten the analyzed interval if the analyzer reports a size limit.
3. Set bias at the desired resting value. Gain multiplies the measured feature, then min/max clamp it. Attack and release are rational seconds. Compare `explain` at a quiet and a loud frame and inspect raw versus smoothed values. Use `swatch` on those frames and play a join preview before increasing gain. An inferred beat requires confidence; onset-following remains possible when BPM is unknown.
4. Supported reaction targets include clip opacity, x, y and scale, title scale and numeric effect parameters. Give each target one driver. To bake an externally computed curve instead, use a control with value, interpolation and strictly increasing rational project-time keys. Numeric controls support linear and ease-in-out interpolation. Ease-in-out uses smoothstep between adjacent keys. Other supported types use hold. Strings and audio feedback targets are unavailable.

## Subtitle an interview

Attach a source-timed SRT to a video stream and use revision-checked patches to correct cues. See [Typeset source-relative captions](design.md#typeset-source-relative-captions) for the attachment and glossary fields. If the cues already describe Sequence time, `freej edit import-srt subtitles.srt --json` can supply ID, begin, end and text for styled title objects instead. Give each title a unique ID and keep it inside the timeline. Validate the font hash, glyph coverage, safe area and wrap width. Use `explain PROJECT --frame N --json` at the first frame and exclusive end of a cue to check placement and disappearance.
