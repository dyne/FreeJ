# Blender over moving footage

Run from this directory with the Linux static release or a Blender-enabled
compatibility build:

```sh
freej -s 128x96 -j show.js
```

The static Linux build enables `FREEJ_WITH_BLENDER` by default and renders on
the CPU with Ray. `RAY_ENABLE_REF_IMPL` and `RAY_ENABLE_SIMD_IMPL` control the
compiled CPU implementations. `RAY_ENABLE_ASM_CONV` optionally enables generated
denoiser kernels. Vulkan, DirectX, Metal, GPU debug and PIX are disabled in this
profile. Ray uses path tracing, so lighting and frame times can differ from the
EGL renderer.

On compatibility builds, enable `FREEJ_WITH_BLENDER=ON` and provide host EGL
and a graphics driver. Headless Mesa can use `SDL_VIDEODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, and `EGL_PLATFORM=surfaceless`.

Press Esc to close. Use FreeJ's existing recording/output controls to capture a show.

`scene.glb` is the unchanged original Blender 4.5.9 sampled export: named
`Assembly`, `AccentLeft`, `AccentRight`, embedded PNG, and a one-second
`Animation` clip. `moving.mkv` is a real two-second FFV1 moving-bar video.
`clicks.wav` supplies deterministic decoded-file beat timing. The 25 fps show
advances the native clip in seconds and briefly scales AccentLeft to 1.4 after
each detected click. The file cue controls animation; it is not speaker output.
Replace the video and soundtrack with local files for a performance.

List parts/clips/cameras with `scene.parts()`, `scene.clips()`, `scene.cameras()`.
Use returned IDs for reliable part selection; `scene.selectClip('Animation')`
selects the clip. This fixture has no authored cameras or lights. FreeJ frames
the rest bounds from +Z with 45° vertical FOV and a 10% sphere margin. It adds
neutral white hemisphere intensity .6 and directional intensity 2 from +Z only
when no authored scene lights exist. An authored camera is selected with
`scene.selectCamera(scene.cameras()[0].id)`; null returns to automatic framing.

For exact replay pause the transport and call `scene.sample(seconds)` after
setting controls. `scene.clearPart(id)` restores authored channels at that time.
See [the JavaScript contract](blender-javascript.md) for coordinates, live versus
exact publication and handle invalidation. An artist export recipe is included
in [Blender export](blender-export.md). All media here is original CC0 artwork;
see [the media license](LICENSE-media.txt). Renderer notices ship under
`share/doc/freej/threepp` in the enabled installation; shaders are embedded in
the library, with no runtime source-tree lookup.
