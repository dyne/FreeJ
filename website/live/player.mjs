async function sceneSource(scene, signal) {
  if (typeof scene?.textContent === 'string') {
    const url = scene.getAttribute('src')
    scene = url === null ? { text: scene.textContent } : { url }
  }
  if (typeof scene?.text === 'string' && scene.url === undefined) return scene.text
  if (scene?.text !== undefined || !scene?.url) throw new TypeError('Supply scene text or a scene URL.')
  const url = new URL(scene.url, document.baseURI)
  if (url.origin !== location.origin) throw new Error('Scene scripts must be served from the same origin.')
  const response = await fetch(url, { mode: 'same-origin', signal })
  if (!response.ok) throw new Error('Could not load scene (' + response.status + ').')
  return response.text()
}

/**
 * Play a scene in a dedicated WASI worker. Scene input is a script element,
 * {text: '...'}, or {url: '...'} resolved against the document.
 */
export function playFreej(canvas, scene, { fps = 25, onFrame = () => {}, onError = console.error } = {}) {
  const { width, height } = canvas
  const context = canvas.getContext('2d')
  if (!context) throw new Error('A 2D canvas is required.')
  if (!Number.isFinite(fps) || fps < 1 || fps > 60) throw new RangeError('FPS must be between 1 and 60.')
  const workerURL = new URL('./worker.mjs', import.meta.url)
  const worker = new Worker(workerURL, { type: 'module' })
  const abort = new AbortController()
  let request = 0
  let start
  let next = 0
  const interval = 1000 / fps
  let pending = false

  function stop() {
    abort.abort()
    cancelAnimationFrame(request)
    worker.terminate()
  }
  function fail(error) {
    if (abort.signal.aborted) return
    stop()
    onError(error)
  }
  function tick(now) {
    if (abort.signal.aborted) return
    start ??= now
    const elapsed = now - start
    if (!pending && elapsed + 1 >= next) {
      next = (Math.floor((elapsed + 1) / interval) + 1) * interval
      pending = true
      worker.postMessage({ type: 'frame', seconds: elapsed / 1000 })
    }
    request = requestAnimationFrame(tick)
  }

  worker.onmessage = ({ data }) => {
    if (abort.signal.aborted) return
    if (data.type === 'ready') {
      request = requestAnimationFrame(tick)
    } else if (data.type === 'frame') {
      pending = false
      context.putImageData(new ImageData(data.pixels, width, height), 0, 0)
      onFrame()
    } else if (data.type === 'error') {
      fail(new Error(data.message))
    }
  }
  worker.onerror = event => fail(new Error(event.message || 'FreeJ worker could not start.'))
  sceneSource(scene, abort.signal).then(source => {
    if (!abort.signal.aborted) worker.postMessage({ type: 'load', source, width, height })
  }, fail)
  return { stop }
}
