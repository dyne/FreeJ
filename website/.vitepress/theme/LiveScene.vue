<script setup>
import { onBeforeUnmount, ref } from 'vue'
import { withBase } from 'vitepress'

const canvas = ref()
const source = ref('emblem')
const busy = ref(false)
const status = ref('')
let player
let attempt = 0

const inline = `
function scene(frame, time) {
  const shape = frame.vector(g => {
    g.color(0x24bcb1ff);
    g.circle_fill(160, 96, 42 + 14 * Math.sin(time * 3));
  });
  return Math.floor(time) % 2 ? frame.filter(shape, "invert0r") : shape;
}`

function stop() {
  attempt++
  player?.stop()
  player = undefined
  busy.value = false
}

async function toggle() {
  if (busy.value) {
    stop()
    status.value = 'Stopped'
    return
  }
  const id = ++attempt
  busy.value = true
  status.value = 'Loading FreeJ'
  try {
    const { playFreej } = await import(/* @vite-ignore */ withBase('/freej-live/player.mjs'))
    if (id !== attempt) return
    const script = source.value === 'emblem'
      ? { url: withBase('/freej-live/examples/liquid-emblem.js') }
      : { text: inline }
    player = playFreej(canvas.value, script, {
      onFrame() { if (status.value !== 'Playing') status.value = 'Playing' },
      onError(error) {
        stop()
        status.value = error.message
      }
    })
  } catch (error) {
    if (id === attempt) {
      stop()
      status.value = error.message
    }
  }
}

onBeforeUnmount(stop)
</script>

<template>
  <div class="live-demo">
    <canvas ref="canvas" width="320" height="192" aria-label="Live FreeJ scene" />
    <div class="controls">
      <label for="freej-scene">Scene</label>
      <select id="freej-scene" v-model="source" :disabled="busy">
        <option value="emblem">Liquid emblem · scene file</option>
        <option value="inline">Pulsing circle · inline scene</option>
      </select>
      <button type="button" @click="toggle">{{ busy ? 'Stop' : 'Play' }}</button>
    </div>
    <p role="status">{{ status }}</p>
  </div>
</template>

<style scoped>
.live-demo {
  max-width: 42rem;
}

canvas {
  display: block;
  width: 100%;
  height: auto;
  background: #0d141d;
  border: 1px solid var(--vp-c-divider);
  border-radius: 0.65rem;
}

.controls {
  display: flex;
  flex-wrap: wrap;
  gap: 0.6rem;
  align-items: center;
  margin-top: 0.8rem;
}

.controls button,
.controls select {
  padding: 0.3rem 0.7rem;
  border: 1px solid var(--vp-c-divider);
  border-radius: 0.3rem;
}

.controls select {
  background: var(--vp-c-bg-soft);
}

.controls button {
  background: var(--vp-button-brand-bg);
  color: var(--vp-button-brand-text);
}
</style>
