# BlenderLayer JavaScript contract

Native Linux builds configured with `FREEJ_WITH_BLENDER=ON` register
`BlenderLayer(width, height)`, a normal `Layer` owned by its show realm. Dimensions
are integer pixels in 1..8192. OFF builds expose no constructor or factory;
check `typeof BlenderLayer === 'function'` before using it. Enabled `freej.pc`
capability metadata also lists `blender`. The Linux static release enables it
by default with the Ray CPU renderer. Compatibility builds use host EGL and a
graphics driver. For headless Mesa use
`LIBGL_ALWAYS_SOFTWARE=1 EGL_PLATFORM=surfaceless`.

Ray maps the glTF mesh, materials, transforms, cameras and punctual lights to
its path tracer. It samples edges and translucent surfaces. Lighting, texture
sampling and frame times can differ from EGL. The CPU adapter does not transfer
per-vertex colors or custom texture sampler settings.

`open(path)` loads an embedded-resource GLB atomically and publishes its first
frame. A failed open throws its cause and preserves the previous scene and
handles. `close()` joins producers and releases the scene. The normal show
unload also closes and releases owned layers. Inventory and scene-control
methods require an open scene and throw for a closed layer.

`parts()`, `clips()` and `cameras()` return arrays of `{id, name, index}`; clips
also include `duration` in seconds. IDs are opaque generation-bearing strings.
Keep the returned IDs unchanged. Every successful open invalidates all previous
IDs, including an open of the same file. Methods accept an ID or a unique name;
duplicate names throw with candidate IDs. Use IDs for duplicate or empty names.
The emitted `@digits:digits:part` / `@digits:digits:clip` grammar is reserved:
an unmatched token always throws as stale and never falls back to author names.
If an artist uses such a name, address it through its fresh inventory ID.

`selectClip(idOrName)` resets that clip to time zero and pauses it.
`selectCamera(idOrName)` uses an authored camera; `selectCamera(null)` restores
the default framing. `setLoop(boolean)`, `play()` and `pause()` control the
native monotonic-clock transport. Read `playing` and `seconds` for transport
state. Time and clip durations use seconds. `seek(seconds)` and its alias
`sample(seconds)` accept finite nonnegative times and return true on success,
applying native loop/clamp rules. They wait for that exact frame to
pass filters and enter the ordinary Layer frame store; errors or superseding
operations throw. `frameSeconds` is the latest published sample time. Use
`pause()` before using `sample()` inside a frame callback for deterministic
export/replay. Seeking preserves the playing state; a running producer can
subsequently publish later live frames.

`setPart(idOrName, controls)` replaces that part's complete override record.
Controls contain optional `position`, `rotation`, `scale` arrays of exactly
three finite numbers or nulls, and optional `visible` (boolean or null).
Omitted fields and null axes retain the authored animation sampled at the
current time. Position and scale are in the part's local glTF coordinates:
right-handed, +Y up, distance in meters. Rotation uses intrinsic XYZ Euler
angles in radians. A parent's transform and visibility still affect children.
`getPart(idOrName)` returns the override record, with unoverridden channels
represented as null; it does not return the evaluated pose.
`clearPart(idOrName)` removes all overrides, restoring the current authored
sample rather than a saved earlier frame.

Transport changes, camera selection and part overrides queue live redraws;
while paused they redraw at the frozen time. For a live show attach with
`add_layer(layer)`, choose `set_blit('SRCALPHA')`, and `start()` the normal Layer
producer. A `setPart` followed by `sample(time)` ensures that cue is visible in
the current callback. No new saved-edit YAML syntax is provided.

```js
const scene = new BlenderLayer(640, 360);
scene.open('scene.glb');
const accent = scene.parts().find(part => part.name === 'AccentLeft').id;
scene.selectClip(scene.clips()[0].id);
scene.setLoop(true);
scene.set_blit('SRCALPHA');
add_layer(scene); scene.start(); scene.play();
scene.setPart(accent, {scale: [1.2, 1.2, 1.2]});
scene.pause();
scene.sample(0.5); // exact half-second publication, including that override
scene.clearPart(accent);
```
