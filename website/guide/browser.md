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
