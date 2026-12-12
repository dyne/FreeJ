# Blender export fixtures

The original triangle artwork, two-by-two color texture, authored motion,
`export-fixture.py`, and metadata variants in `fixtures/` were created for FreeJ.
They are dedicated to the public domain under **CC0-1.0**:
<https://creativecommons.org/publicdomain/zero/1.0/>. There are no external art
assets. `fixtures/SHA256SUMS` records every GLB and the evaluated-pose JSON.
The fixture files are regular checked-in files; tests require no network or
Blender installation.

Generator: **Blender 4.5.9 LTS**, build hash `8bf95cbd38d1`, glTF exporter
`Khronos glTF Blender I/O v4.5.51`. The official Linux x64 portable archive is
<https://download.blender.org/release/Blender4.5/blender-4.5.9-linux-x64.tar.xz>,
SHA256 `dcdc3eca6c9825bb35a8033b689c053f3cb5a9b0cd2a61b2eac2a49436b4ad3d`,
as published in `blender-4.5.9.sha256` in the same directory. Blender itself is
GPL licensed; the archive is a regeneration tool, not a shipped dependency.
The exporter documentation is <https://docs.blender.org/manual/en/latest/addons/import_export/scene_gltf2.html>.

From the repository root, with that executable available:

```sh
BLENDER=/absolute/path/to/blender-4.5.9-linux-x64/blender
"$BLENDER" -b --factory-startup --python-exit-code 1 \
  --python tests/blender/export-fixture.py -- /outside/source/new-fixtures
python3 tests/blender/derive-fixtures.py /outside/source/new-fixtures
python3 tests/blender/test-export-fixture.py /outside/source/new-fixtures
```

`verify-regeneration.py --blender "$BLENDER" --output /outside/source/new-directory`
runs all three commands and compares every output byte with the committed files.
The output directory must not exist. Regeneration is a separate verification;
`blender-export-fixture` only inspects the committed assets offline.

`Assembly` (source node 2, translation `(1,0,0)`) owns distinct mesh nodes 0
`AccentLeft` and 1 `AccentRight`. Both triangles have glTF positions `(0,0,0)`,
`(1.5,0,0)`, `(0.25,1,0)` and UVs; the right child starts at `(0,0,-2)`.
The embedded PNG's bottom row is red/green and its top row blue/yellow, all
opaque. The material uses the texture as base color, metallic 0, roughness 1.

One merged `Animation` clip addresses node 0 and node 1 by distinct channels.
At 24 fps, frames 0–24 contain two authored BEZIER keys. Time handles at 8 and
16 make time linear; value controls `(0,0,0,end)` give the asymmetric ease
`x=end*t³`, where `end=4` for node 0 and `end=-2` for node 1. Parent world X
adds 1. At `t=0.5`, local X is `(0.5,-0.25)` and world X `(1.5,0.75)`;
straight endpoint interpolation instead gives local `(2,-1)`. Tolerance is
`2e-5`. `blender-evaluated.json` captures evaluated bpy local/world values at
0, .25, .5, .75 and 1 seconds, separately checked against this formula.

Both exports use ACTIVE_ACTIONS, optimization disabled, and the same scene.
`authored-cubic.glb` disables Always Sample Animations and retains two
CUBICSPLINE keys per channel, with outgoing initial derivative 0 and incoming
final derivative `3*end`. It is an intentional unsupported-input fixture.
`baked-linear.glb` enables Always Sample Animations with frame step 1 and
contains 25 LINEAR samples per channel. SCENE export mode always bakes and
therefore cannot provide the raw cubic comparison. No animation buffer is
manually manufactured or modified. `static.glb` clears actions and exports
the same model at rest with animations disabled.

`derive-fixtures.py` retains all binary data and node indices. Duplicate-name
and empty-name variants modify only the names of nodes 0/1 (respectively both
`Accent`, or absent/empty). Their animation channels and target indices remain
byte-equivalent in meaning. Camera/light variants derive from the static GLB,
adding only metadata, node 3 `RigParent`, and child node 4. In the perspective
and light variants, both mesh nodes rotate +90° about Y to face +X; the triangle
buffers stay unchanged. This gives visible geometry and a surface facing the
directional light. The orthographic variant retains the original mesh transforms.

| Fixture | Independent glTF-space expectation |
| --- | --- |
| perspective-camera | Parent `(2,3,4)`, +90° Y rotation, child `(0,0,5)`: world eye `(7,3,4)`, forward `(-1,0,0)`. Y FOV π/2, explicit aspect 2, near .1/far 100. World `(3,4,4)` has camera `(0,1,-4)`, NDC `(0,.25)`; `(3,3,0)` has NDC `(.5,0)`. Explicit aspect keeps this projection on resize. |
| orthographic-camera | Identity parent, child world `(0,0,4)`, forward `(0,0,-1)`. xmag 2/ymag 1, near .1/far 10. World `(1,.5,0)` projects to NDC `(.5,.5)`, independent of output aspect. |
| punctual-light | Same parent/child transform as perspective camera: directional `KHR_lights_punctual`, world direction `(-1,0,0)`, color `(1,.5,.25)`, intensity 3. No fallback light should be added when selected scene contains it. |

These expectations use glTF's camera/light local -Z and elementary rigid
transforms and projection equations. The offline test implements those equations
independently of threepp and checks the raw definitions and bindings. The
perspective fixture's first triangle vertex `(.25,1,0)` becomes world
`(1,1,-.25)` and NDC `(4.25/12,-1/3)`, inside the frustum. The light variant's
surface normal is +X and its Lambert cosine toward the light is 1.
