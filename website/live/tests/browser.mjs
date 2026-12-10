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
} finally {
  socket?.close()
  if (browser.exitCode === null && browser.pid) {
    browser.kill()
    await once(browser, 'exit')
  }
  server.close()
  await rm(profile, { recursive: true, force: true, maxRetries: 3 })
}
