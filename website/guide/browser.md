<script setup>
import { withBase } from 'vitepress'
import LiveScene from '../.vitepress/theme/LiveScene.vue'
</script>

# Run a FreeJ scene in the browser

Play the liquid emblem from a JavaScript file on this site or switch to the
inline scene. Both animate in SpiderMonkey and render through FreeJ's vector
painter. As the animation runs, frei0r filters enter and leave the scene.

<LiveScene />

Start with the <a :href="withBase('/freej-live/examples/')">standalone HTML
examples</a> or open the <a :href="withBase('/freej-live/README.md')">API and
effect reference</a>. The <a :href="withBase('/freej-live/effects.json')">effect
registry in JSON</a> lists all 172 effects and their controls. The bundle
excludes GL and OpenCV.

## Add your own controls

Use `createFreejPlayer()` when your page controls when the scene starts.
Call `play()` to start or resume, `pause()` to hold the current frame, and
`stop()` to restart from zero next time. Set a duration in seconds and use
`setLoop()` to switch looping on or off from your page.

With `pointer: true`, the scene receives mouse, touch and pen actions in
`frame.pointerEvents`. The page can also send its own canvas coordinates
using `sendPointer()`. Try the <a :href="withBase('/freej-live/examples/controls.html')">
interactive example</a> and see the <a :href="withBase('/freej-live/README.md')">
embedding documentation</a> for code you can copy.
