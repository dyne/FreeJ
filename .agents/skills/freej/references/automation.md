# Title an edit and drive a filter from the soundtrack

## Filter A before the wipe or filter the finished output

The [editing guide](../guide/editing-guide.md#compare-filter-placement) runs
both saved variants and compares exact pixels at the midpoint. The filter
placement is `{id,plugin,bypass:false,parameters:{}}`. Invert has no controls.
For a parameterized filter, use supported `pN` IDs from capabilities and
`{value,interpolation,keys}` for each control.

Clip chains run in listed order before transforms and mixers. Track chains
follow their composed track. `master_effects.before_titles` and
`master_effects.after_titles` surround titles. Legacy sequence `effects` run
last. Clip controls default to local time and can select `clock:"project"`.
Track and master controls use project time. Check `scoped_effects` in `explain`
for the placement, clock, and evaluated parameters. Reactions can target
unique scoped effect IDs as well as legacy IDs.

See [parameter discovery and animation](layers.md#animate-a-parameter) for a
keyframe example and [custom frequency bands](layers.md#follow-a-frequency-band-in-a-saved-edit)
for a soundtrack reaction with an explicit range in Hz.
To carry the timing of a live cue into clip controls, see
[Bake the cue into a saved edit](choreography.md#bake-the-cue-into-a-saved-edit).

## Sync to the beat or pulse a control

For “sync to the beat”, “on every beat”, “pulse this value”, or
“pulse this parameter”, first identify the existing control the user is pointing
at. Use the current project's layer, clip, title, effect, or script value and
check its range and resting value. Choose the driver from the request and its
context.

- Use [beat analysis and parameter binding](automation.md#sync-a-parameter-to-the-beat)
  for timing against music. Use a native reaction in saved edits and
  [BeatSource in live shows](automation.md#follow-the-beat-in-a-live-show).
- Use [cut suggestions](timeline.md#inspect-and-audition-a-decision)
  with the `on-beat` intent to place a clip end near a beat.
- Use [audio level or frequency bands](automation.md#choose-a-signal-and-check-the-response)
  for requests to follow kick strength, bass energy, or loudness.
- Use [timed parameter keys or the show's clock](layers.md#animate-a-parameter)
  for a pulse without an audio cue. Start at the current value, rise or dip to
  the requested accent, then return. Repeat when the cue calls for repetition.

## Sync a parameter to the beat

For a runnable example, use the [recorded soundtrack sequence](layers.md#follow-a-recorded-soundtrack).

Read the current project or show to resolve the requested control. For a saved
effect, find the installed plugin and supported numeric parameter in
`freej edit capabilities --json`, then address the effect **occurrence ID** in
the project. Native reactions also support clip opacity, x, y and scale, and
title scale. Keep the existing resting value and the target's domain. A saved
target accepts one reaction and rejects explicit keys on the same control.
If it already has a driver, preserve its behavior when choosing how to combine
the requested pulse with it.

Check `freej edit schema analysis` for `btrack-v1` and
`freej edit schema react` for the beat features of the actual binary. Use the
intended soundtrack tap, such as `pre:music` for a track named `music` before
track gain, mute, or ducking. To check acquisition and beat times, save
`{"detector":"btrack-v1"}` in a settings file and run
`freej edit analyze PROJECT --tap pre:music --settings beat-settings.json --json`.
Use the same tap and detector in the reaction. If the build lacks beat tracking,
report that capability gap before choosing an alternative signal.

Use `beat_pulse` for an accent at each confirmed beat, `beat_phase` for a sweep
between beats, and `beat_bpm` for controls driven by the tempo estimate. Hold the
resting value until the tracker acquires a beat. For cues on the first beat of
each bar, use authored bar markers.

For an existing Brightness occurrence named `grade` with `p1` resting at 0.5,
add a reaction like this to the project's `audio_reactions` list.

```yaml
audio_reactions:
  - id: beat-grade
    target:
      kind: effect
      id: grade
      parameter: p1
    tap: pre:music
    feature: beat_pulse
    analysis:
      detector: btrack-v1
    pulse_duration:
      num: 1
      den: 8
    bias: 0.5
    gain: 0.25
    min: 0.5
    max: 0.75
    attack:
      num: 0
      den: 1
    release:
      num: 1
      den: 8
```

The mapping clamps `bias + gain × feature` to the chosen bounds. Short pulses
can fall between output frames, so choose a duration that the picture cadence
will sample. Validate the edit and compare `freej edit explain PROJECT --frame N`
at a resting frame and a beat frame. Check `audio_reactions[].point.raw` and
`audio_reactions[].point.value` for the signal and the value applied to the
target. Use `swatch` or playback to verify the visual response.

## Follow the beat in a live show

See the [file and PipeWire examples](scripting.md#script-beat-timing).

Check that `BeatSource` is available. Use `new BeatSource(audioJack)` for a
PipeWire source or `new BeatSource(path, stream)` for a local file with a
zero-based stream index. Use `source.onBeat(fn)` to start an accent and
`source.getBeatState().phase` for motion between beats. For file-driven
callbacks, advance the source with the actual show playhead in decoded file
time using `source.advanceTo(time)`. Hold the resting value while phase is
`null`.

Apply the pulse to the existing script value or parameter and return it to its
resting value on the show's clock. Use the live descriptor from
`Picture.catalog()` to find the parameter ID, or use the existing layer or
filter setter. When calling `node.set(parameters)`, include the other controls
you want to retain. Unsubscribe when the cue ends.

## Title and soundtrack recipe

Start with the [three-second interview project](timeline.md#start-a-sequence-from-a-probed-asset).
Run `freej edit capabilities --json` and choose a render-supported filter with
a supported numeric parameter. The static release advertises Brightness as
`builtin:brightness` with level `p1`. If display names collide, use the
provider and build identity to choose the exact plugin. Follow the reported
effect geometry and parameter domains.

Save a sibling copy of `rough.json` as `graded.json`, advance its revision
and add these properties to its top-level object. The `audio` in `pre:audio`
is the track ID. Playback and render both evaluate the reaction.

```json
{
  "effects": [{"id": "grade", "plugin": "builtin:brightness", "bypass": false, "parameters": {}}],
  "audio_reactions": [{
    "id": "bass-grade", "target": {"kind": "effect", "id": "grade", "parameter": "p1"},
    "tap": "pre:audio", "feature": "band:bass", "analysis": {"window": 1024, "hop": 256},
    "bias": 0.5, "gain": 1.0, "min": 0.5, "max": 0.8,
    "attack": {"num": 1, "den": 100}, "release": {"num": 1, "den": 8}
  }]
}
```

For an opening title, copy the `opening` object from the
[keynote project](../guide/editor-demo/keynote/project.json) into the
`titles` array. Put the interview example's `DejaVuSans.ttf` beside the
sequence and set `font.path` to that filename. Retain its matching SHA-256
or calculate a new digest if you change the font. Set `text` to “River at
dawn”, `end` to `{"num":1,"den":1}`, size to 28, wrap width to 480, and
`transform.x` and `transform.y` to 20 and 25.

```sh
freej edit validate graded.json --json
freej edit explain graded.json --frame 24 --json
freej edit explain graded.json --frame 25 --json
freej edit swatch graded.json --frame 24 -o graded-24
freej edit play graded.json
```

Frame 24 is the final titled frame and frame 25 is the first without it.
Check the title boundary and watch the grade respond during playback.

## Choose a signal and check the response

For “on the beat”, use [beat analysis and parameter binding](#sync-a-parameter-to-the-beat).
For “pulse with kick strength” or “follow the bass”, use the level, attack, or
band workflow below.

1. Run `freej edit analyze rough.json --tap pre:audio --cache fft-cache > analysis.yaml`. Inspect the distribution of the chosen band and the timing of attacks. Use pre:music to follow a separate music track before ducking or master for the audible mix. Band names follow the analysis settings. The default bass band spans 20–250 Hz.
2. Select rms for sustained level, peak for excursions, onset_strength for attacks or band:NAME for spectral energy. Define custom bands with name, low_hz and high_hz in the analysis settings; use the same settings in the reaction. A larger FFT window improves frequency resolution and can anticipate changes by half a window. Hop controls temporal spacing. Increase hop or shorten the analyzed interval if the analyzer reports a size limit.
3. Set bias at the desired resting value. Gain multiplies the measured feature, then min/max clamp it. Attack and release are rational seconds. Compare `explain` at a quiet and a loud frame and inspect raw versus smoothed values. Use `swatch` on those frames and play a join preview before increasing gain. An inferred beat requires confidence; onset-following remains possible when BPM is unknown.
4. Supported reaction targets include clip opacity, x, y and scale, title scale and numeric effect parameters. Give each target one driver. To bake an externally computed curve instead, use a control with value, interpolation and strictly increasing rational project-time keys. Numeric controls support linear and ease-in-out interpolation. Ease-in-out uses smoothstep between adjacent keys. Other supported types use hold. Strings and audio feedback targets are unavailable.

## Subtitle an interview

Attach a source-timed SRT to a video stream and use revision-checked patches to correct cues. See [Typeset source-relative captions](design.md#typeset-source-relative-captions) for the attachment and glossary fields. If the cues already describe Sequence time, `freej edit import-srt subtitles.srt --json` can supply ID, begin, end and text for styled title objects instead. Give each title a unique ID and keep it inside the timeline. Validate the font hash, glyph coverage, safe area and wrap width. Use `explain PROJECT --frame N --json` at the first frame and exclusive end of a cue to check placement and disappearance.
