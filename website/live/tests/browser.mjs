import { strict as assert } from 'node:assert'
import { spawn } from 'node:child_process'
import { createServer } from 'node:http'
import { once } from 'node:events'
import { mkdtemp, readFile, rm } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { extname, join, resolve, sep } from 'node:path'
import { setTimeout as delay } from 'node:timers/promises'

const root = resolve(process.argv[2])
const base = process.argv[3] ?? '/freej/'
const types = { '.js': 'text/javascript', '.mjs': 'text/javascript', '.wasm': 'application/wasm',
                '.html': 'text/html', '.css': 'text/css' }
const server = createServer(async (req, res) => {
  const path = new URL(req.url, 'http://localhost').pathname
  if (path === base + 'freej-live/examples/redirect.js') {
    res.writeHead(302, { Location: './scene.js' }).end()
    return
  }
  const rest = path.startsWith(base) ? path.slice(base.length) : ''
  const file = resolve(root, rest.endsWith('/') ? rest + 'index.html' : rest)
  if (rest && file.startsWith(root + sep)) {
    try {
      const body = await readFile(file)
      res.writeHead(200, { 'Content-Type': types[extname(file)] ?? 'application/octet-stream' })
      res.end(body)
      return
    } catch (error) {
      if (error.code !== 'ENOENT' && error.code !== 'EISDIR') throw error
    }
  }
  res.writeHead(404).end()
})
server.listen(0, '127.0.0.1')
await once(server, 'listening')
const origin = 'http://127.0.0.1:' + server.address().port
const profile = await mkdtemp(join(tmpdir(), 'freej-chrome-'))
const browser = spawn(process.env.CHROME_BIN ?? 'google-chrome', [
  '--headless', '--disable-gpu', '--disable-dev-shm-usage', '--no-first-run',
  '--user-data-dir=' + profile, '--remote-debugging-port=0', 'about:blank'
], { stdio: ['ignore', 'ignore', 'pipe'] })
let browserFailure
browser.on('error', error => { browserFailure = error })
let browserMessages = ''
browser.stderr.on('data', data => { browserMessages = (browserMessages + data).slice(-2000) })
let socket

async function until(probe) {
  const deadline = Date.now() + 20000
  while (Date.now() < deadline) {
    if (browserFailure) throw browserFailure
    if (browser.exitCode !== null) throw new Error('Chrome exited: ' + browserMessages)
    const result = await probe()
    if (result) return result
    await delay(50)
  }
  throw new Error('Timed out waiting for a browser result.')
}

try {
  const port = await until(async () => {
    try { return (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).split('\n')[0] }
    catch (error) { if (error.code !== 'ENOENT') throw error }
  })
  const tabs = await (await fetch('http://127.0.0.1:' + port + '/json/list')).json()
  socket = new WebSocket(tabs.find(tab => tab.type === 'page').webSocketDebuggerUrl)
  await Promise.race([once(socket, 'open'), once(socket, 'error').then(() => { throw Error('Chrome socket failed') })])
  let id = 0
  const pending = new Map()
  socket.addEventListener('message', ({ data }) => {
    const message = JSON.parse(data)
    if (!pending.has(message.id)) return
    const { done, fail, timer } = pending.get(message.id)
    clearTimeout(timer)
    pending.delete(message.id)
    if (message.error) fail(Error(message.error.message))
    else done(message.result)
  })
  function call(method, params = {}) {
    return new Promise((done, fail) => {
      const request = ++id
      const timer = setTimeout(() => {
        pending.delete(request)
        fail(Error('Chrome command timed out: ' + method))
      }, 20000)
      pending.set(request, { done, fail, timer })
      socket.send(JSON.stringify({ id: request, method, params }))
    })
  }
  async function evaluate(expression) {
    const result = await call('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true })
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text)
    return result.result.value
  }
  async function visit(path, selector) {
    await call('Page.navigate', { url: origin + base + path })
    await until(() => evaluate(`document.readyState === 'complete' &&
       location.pathname === ${JSON.stringify(base + path)} &&
       !!document.querySelector(${JSON.stringify(selector)})`).catch(() => false))
  }

  await visit('freej-live/examples/', 'button[data-play]')
  await evaluate(`document.querySelector('[data-play="inline"]').click();
    document.querySelector('[data-play="external"]').click()`)
  const states = await until(async () => {
    const values = await evaluate(`['inline','external'].map(id =>
       document.querySelector('#' + id + '-status').textContent)`)
    return values.every(value => value && value !== 'Loading') && values
  })
  assert.deepEqual(states, ['Playing', 'Playing'])
  const previous = await evaluate(`document.querySelector('#external-output').toDataURL()`)
  await until(() => evaluate(`document.querySelector('#external-output').toDataURL() !== ${JSON.stringify(previous)}`))
  assert.equal(await evaluate(`document.querySelector('#inline-output').getContext('2d').getImageData(160,96,1,1).data[3]`), 255)
  const stopped = await evaluate(`document.querySelector('[data-play="external"]').click();
    document.querySelector('#external-output').toDataURL()`)
  await delay(300)
  assert.equal(await evaluate(`document.querySelector('#external-output').toDataURL()`), stopped)
  assert.match(await evaluate(`(async () => {
    const {playFreej} = await import('../player.mjs');
    return await new Promise(resolve => playFreej(
      document.querySelector('#external-output'), {url:'http://example.invalid/scene.js'},
      {onError: error => resolve(error.message)}));
  })()`), /same origin/)
  assert.equal(await evaluate(`(async () => {
    const {playFreej} = await import('../player.mjs');
    return await new Promise((resolve, reject) => {
      const instance = playFreej(document.querySelector('#external-output'), {url:'./redirect.js'}, {
        onFrame() { instance.stop(); resolve(true) },
        onError: reject
      });
    });
  })()`), true)

  await visit('guide/browser.html', '.live-demo button')
  await evaluate(`document.querySelector('.live-demo button').click()`)
  await until(() => evaluate(`document.querySelector('.live-demo [role=status]').textContent === 'Playing'`))
  assert.equal(await evaluate(`document.querySelector('.live-demo canvas').getContext('2d').getImageData(0,0,1,1).data[3]`), 255)
  console.log('PASS browser canvas, inline script, same-origin script file, cross-origin rejection and VitePress demo')

  await visit('freej-live/examples/controls.html', '#play')
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Ready')
  await evaluate(`document.querySelector('#play').click()`)
  await until(() => evaluate(`document.querySelector('#status').value === 'Playing'`))
  const colorAt = (x, y) => evaluate(`Array.from(document.querySelector('#output').getContext('2d')
    .getImageData(${x}, ${y}, 1, 1).data).join(',')`)
  const point = (x, y) => evaluate(`(() => {
    const canvas = document.querySelector('#output')
    const bounds = canvas.getBoundingClientRect()
    return { x: bounds.left + ${x} * bounds.width / canvas.width,
             y: bounds.top + ${y} * bounds.height / canvas.height }
  })()`)
  const mouse = await point(80, 48)
  await call('Input.dispatchMouseEvent', { type: 'mouseMoved', ...mouse })
  await until(async () => await colorAt(80, 48) === '55,200,188,255')
  await call('Input.dispatchMouseEvent', { type: 'mousePressed', ...mouse, button: 'left', clickCount: 1 })
  await call('Input.dispatchMouseEvent', { type: 'mouseReleased', ...mouse, button: 'left', clickCount: 1 })
  await until(async () => await colorAt(80, 48) === '242,157,84,255')
  const touch = await point(240, 144)
  await call('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [touch] })
  await until(async () => await colorAt(240, 144) === '242,157,84,255')
  await call('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] })
  await until(async () => await colorAt(240, 144) === '55,200,188,255')
  await evaluate(`document.querySelector('#center').click()`)
  await until(async () => await colorAt(160, 96) === '242,157,84,255')

  const paused = await evaluate(`document.querySelector('#pause').click();
    document.querySelector('#output').toDataURL()`)
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Paused')
  await delay(150)
  assert.equal(await evaluate(`document.querySelector('#output').toDataURL()`), paused)
  await evaluate(`document.querySelector('#play').click()`)
  await until(() => evaluate(`document.querySelector('#output').toDataURL() !== ${JSON.stringify(paused)}`))
  await evaluate(`document.querySelector('#stop').click(); document.querySelector('#play').click()`)
  await until(async () => await colorAt(160, 96) === '55,200,188,255')
  await evaluate(`document.querySelector('#stop').click()`)
  console.log('PASS packaged controls example, CSS-scaled mouse and touch input, manual click, pause, resume and restart')

  await evaluate(`(async () => {
    const {createFreejPlayer} = await import('../player.mjs')
    const canvas = document.createElement('canvas')
    canvas.width = canvas.height = 16
    window.times = []
    window.ends = 0
    window.playback = createFreejPlayer(canvas, {text: 'function scene(frame) { return frame.vector(() => {}) }'}, {
      duration: 0.35, loop: true,
      onFrame(seconds) { times.push(seconds) },
      onEnded() { ends++ }
    })
    playback.play()
  })()`)
  await until(() => evaluate(`times.some((seconds, index) => index > 0 && seconds < times[index - 1])`))
  const timing = await evaluate(`({
    startsAtZero: times[0] === 0,
    belowDuration: times.every(seconds => seconds >= 0 && seconds < 0.35),
    ends
  })`)
  assert.deepEqual(timing, { startsAtZero: true, belowDuration: true, ends: 0 })
  await evaluate(`playback.setLoop(false)`)
  await until(() => evaluate(`ends === 1`))
  assert.equal(await evaluate(`times.at(-1)`), 0.35)
  assert.equal(await evaluate(`playback.sendPointer({type: 'click', x: 4, y: 4})`), false)
  console.log('PASS timed playback, clock wrap, live loop toggle and natural end')

  await visit('freej-live/examples/svg.html', '#play')
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Ready')
  await evaluate(`document.querySelector('#play').click()`)
  await until(() => evaluate(`document.querySelector('#status').value === 'Playing'`))
  const svgFrame = await evaluate(`document.querySelector('#output').toDataURL()`)
  await until(() => evaluate(`document.querySelector('#output').toDataURL() !== ${JSON.stringify(svgFrame)}`))
  assert.equal(await colorAt(96, 96), '0,0,0,0')
  assert.equal(await colorAt(122, 96), '57,192,185,255')
  assert.equal(await colorAt(268, 96), '98,113,217,255')

  const clickAt = async (x, y) => {
    const position = await point(x, y)
    await call('Input.dispatchMouseEvent', { type: 'mousePressed', ...position, button: 'left', clickCount: 1 })
    await call('Input.dispatchMouseEvent', { type: 'mouseReleased', ...position, button: 'left', clickCount: 1 })
  }
  await clickAt(268, 96)
  await until(async () => await colorAt(268, 96) === '242,119,107,255')
  assert.equal(await colorAt(96, 96), '0,0,0,0')
  assert.equal(await colorAt(122, 96), '57,192,185,255')
  const stoppedSvg = await evaluate(`document.querySelector('#stop').click();
    document.querySelector('#output').toDataURL()`)
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Stopped')
  await delay(300)
  assert.equal(await evaluate(`document.querySelector('#output').toDataURL()`), stoppedSvg)
  console.log('PASS packaged SVG worker, animated bolt, transparent hole, CSS-scaled picking, recolor and stop')
} finally {
  socket?.close()
  if (browser.exitCode === null && browser.pid) {
    browser.kill()
    await once(browser, 'exit')
  }
  server.close()
  await rm(profile, { recursive: true, force: true, maxRetries: 3 })
}
