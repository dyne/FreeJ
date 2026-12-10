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

const pointerActions = ['pointerdown', 'pointermove', 'pointerup', 'pointercancel', 'click']
const maxPointerEvents = 256

/** Create a stopped player for a scene element, {text}, or same-origin {url}. */
export function createFreejPlayer(canvas, scene, {
  fps = 25, duration, loop = false, pointer = false,
  onFrame = () => {}, onEnded = () => {}, onError = console.error
} = {}) {
  const { width, height } = canvas
  const context = canvas.getContext('2d')
  if (!context) throw new Error('A 2D canvas is required.')
  if (!Number.isFinite(fps) || fps < 1 || fps > 60) throw new RangeError('FPS must be between 1 and 60.')
  if (duration !== undefined && (!Number.isFinite(duration) || duration <= 0))
    throw new RangeError('Duration must be a positive number of seconds.')
  const workerURL = new URL('./worker.mjs', import.meta.url)
  const pointerEvents = []
  const interval = 1000 / fps
  let session
  let playing = false
  let request = null
  let position = 0
  let previousTick
  let nextFrame
  let frameVersion = 0

  function setLoop(enabled) {
    if (typeof enabled !== 'boolean') throw new TypeError('Expected a boolean loop setting.')
    if (enabled && duration === undefined) throw new RangeError('Looping requires a duration.')
    loop = enabled
  }
  setLoop(loop)

  function sendPointer({ type, x, y, pointerId = 0, pointerType = '', button = -1, buttons = 0 }) {
    if (!pointerActions.includes(type) || !Number.isFinite(x) || !Number.isFinite(y) ||
        !Number.isInteger(pointerId) || !['', 'mouse', 'pen', 'touch'].includes(pointerType) ||
        !Number.isInteger(button) || !Number.isInteger(buttons) || buttons < 0)
      throw new TypeError('Expected a pointer action with canvas coordinates.')
    if (!playing) return false
    const event = { type, x, y, pointerId, pointerType, button, buttons }
    const last = pointerEvents.at(-1)
    if (type === 'pointermove' && last?.type === type && last.pointerId === pointerId) {
      pointerEvents[pointerEvents.length - 1] = event
    } else {
      if (pointerEvents.length === maxPointerEvents) pointerEvents.shift()
      pointerEvents.push(event)
    }
    return true
  }

  function capturePointer(event) {
    if (event.type === 'click' && !event.detail) return
    const rect = canvas.getBoundingClientRect()
    if (!rect.width || !rect.height) return
    sendPointer({
      type: event.type,
      x: (event.clientX - rect.left) * width / rect.width,
      y: (event.clientY - rect.top) * height / rect.height,
      pointerId: event.pointerId,
      pointerType: event.pointerType,
      button: event.button,
      buttons: event.buttons
    })
  }

  function schedule() {
    if (playing && session?.ready && request === null) request = requestAnimationFrame(tick)
  }

  function tick(now) {
    request = null
    const elapsed = now - (previousTick ?? now)
    previousTick = now
    position += elapsed / 1000
    const atEnd = duration !== undefined && !loop && position >= duration
    if (atEnd) position = duration
    else if (loop) position %= duration
    nextFrame ??= now
    if (!session.pending && (atEnd || now + 1 >= nextFrame)) {
      nextFrame += interval * (Math.floor((now + 1 - nextFrame) / interval) + 1)
      session.pending = { atEnd, seconds: position, version: frameVersion }
      session.worker.postMessage({
        type: 'frame', seconds: position, pointerEvents: pointerEvents.splice(0)
      })
    }
    schedule()
  }

  function pause() {
    if (!playing) return
    playing = false
    frameVersion++
    if (request !== null) cancelAnimationFrame(request)
    request = null
    previousTick = undefined
    nextFrame = undefined
  }

  function stop() {
    pause()
    if (session) {
      session.abort.abort()
      session.worker.terminate()
      session = undefined
    }
    position = 0
    pointerEvents.length = 0
  }

  function startSession() {
    const worker = new Worker(workerURL, { type: 'module' })
    const abort = new AbortController()
    const active = { worker, abort, ready: false, pending: null }
    session = active
    function fail(error) {
      if (abort.signal.aborted) return
      stop()
      onError(error)
    }
    worker.onmessage = ({ data }) => {
      if (abort.signal.aborted) return
      if (data.type === 'ready') {
        active.ready = true
        schedule()
      } else if (data.type === 'frame') {
        const frame = active.pending
        active.pending = null
        if (frame.version !== frameVersion) return
        context.putImageData(new ImageData(data.pixels, width, height), 0, 0)
        const ended = frame.atEnd && !loop
        if (ended) stop()
        onFrame(frame.seconds)
        if (ended) onEnded()
      } else if (data.type === 'error') {
        fail(new Error(data.message))
      }
    }
    worker.onerror = event => fail(new Error(event.message || 'FreeJ worker could not start.'))
    if (pointer) {
      for (const action of pointerActions)
        canvas.addEventListener(action, capturePointer, { signal: abort.signal })
    }
    sceneSource(scene, abort.signal).then(source => {
      if (!abort.signal.aborted) worker.postMessage({ type: 'load', source, width, height })
    }, fail)
  }

  function play() {
    if (playing) return
    if (!session) startSession()
    playing = true
    schedule()
  }

  return { play, pause, stop, setLoop, sendPointer }
}

/** Start immediately and return the playback controls. */
export function playFreej(canvas, scene, options) {
  const player = createFreejPlayer(canvas, scene, options)
  player.play()
  return player
}
