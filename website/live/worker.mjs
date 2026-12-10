import { createSceneRuntime } from './scene-runtime.mjs'

let runtime
self.onmessage = async ({ data }) => {
  try {
    if (data.type === 'load') {
      const response = await fetch(new URL('./freej-web.wasm', import.meta.url))
      if (!response.ok) throw new Error('Could not load FreeJ WASI (' + response.status + ').')
      const wasmMime = response.headers.get('content-type')?.split(';', 1)[0] === 'application/wasm'
      const module = wasmMime ? await WebAssembly.compileStreaming(response)
                             : await WebAssembly.compile(await response.arrayBuffer())
      runtime = await createSceneRuntime(module)
      runtime.load(data.source, data.width, data.height)
      self.postMessage({ type: 'ready' })
    } else if (data.type === 'frame') {
      const pixels = runtime.frame(data.seconds, data.pointerEvents)
      self.postMessage({ type: 'frame', pixels }, [pixels.buffer])
    }
  } catch (error) {
    self.postMessage({ type: 'error', message: error.message })
  }
}
