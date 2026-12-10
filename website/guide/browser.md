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

## Animate SVG artwork

The <a :href="withBase('/freej-live/examples/svg.html')">bolt and washer scene</a>
loads the artwork once as a `SvgAsset`. Play it and click the square to
change its fill. The shank and washer move together under the named bolt group
and the shank also rotates about its own pivot. The compound washer path has an
even-odd fill rule, so its hole shows the canvas background.

<img :src="withBase('/freej-live/examples/bolt-washer.svg')" width="200" height="100"
     alt="A teal washer with a transparent center, a gold shank, and a blue square" />

<<< ../live/examples/bolt-washer.svg{xml}

The <a :href="withBase('/freej-live/svg-reference.md')">SVG layer and element
reference</a> covers the browser, Node, and native APIs. See the
[native show command](/guide/live#animate-svg-artwork) to run the same artwork
on the mixer.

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
