# Export an artist-named scene from Blender

1. Name the objects and actions you want to address. Export the intended scene
   as **glTF 2.0 → glTF Binary (.glb)** with embedded images/resources, **+Y Up**
   and animations enabled. FreeJ uses the glTF default scene (scene zero if no
   default is specified). No runtime Blender installation is needed.
2. Use triangle meshes, core metallic/roughness materials, base color and PNG/JPEG
   textures. Cameras and `KHR_lights_punctual` lights are supported. Skins,
   morph animations, compressed geometry, external resources and unsupported
   required extensions are rejected during open. Raw .blend and loose .gltf
   are outside this playback format.
3. Bake eased motion to sampled transforms. The verified Blender **4.5.9 LTS**,
   glTF exporter **v4.5.51** recipe uses **Active Actions**, **Always Sample
   Animations**, frame range enabled, frame step **1**, **Slide to Zero**, and
   animation optimization disabled. In bpy these are `export_animation_mode=
   'ACTIVE_ACTIONS'`, `export_force_sampling=True`, `export_frame_range=True`,
   `export_frame_step=1`, `export_anim_slide_to_zero=True`,
   `export_optimize_animation_size=False`, `export_current_frame=False`,
   `export_format='GLB'`, `export_yup=True`, `export_animations=True`.
4. Verify the exported animation samplers are LINEAR or STEP. CUBICSPLINE
   samplers are rejected with a clip/sampler diagnostic and baking hint.
   Turning off Always Sample retains cubic easing in the supplied comparison;
   **Scene** export always bakes and cannot produce that comparison. At 24 fps
   the original one-second motion yields 25 LINEAR samples. Increasing the
   sample rate preserves faster curvature at a cost in file size and loading
   work; reducing it can visibly flatten motion. Choose by inspecting interior
   poses, not only endpoints.
5. Open the GLB and list `parts()`, `clips()` and `cameras()` before writing cues.
   Select a clip, loop it, and use local scale overrides for beats. Positions
   use right-handed glTF meters with +Y up; override rotations are intrinsic
   XYZ radians. Duplicate names require fresh IDs from inventory. Successful
   reopen invalidates all old IDs. Pause and `sample(seconds)` for exact capture.

The installed `scene.glb` preserves the original Blender texture and animation
buffers. Its authored ease is x = endpoint × t³. At .5 seconds AccentLeft's
local x is .5 and AccentRight's is -.25, rather than straight-endpoint values
2 and -1. The repository retains the bpy generator, cubic comparison and
independent Blender evaluated poses under `tests/blender`; these regeneration
tools are not runtime assets. General export documentation:
<https://docs.blender.org/manual/en/latest/addons/import_export/scene_gltf2.html>.
