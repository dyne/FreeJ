import { strict as assert } from 'node:assert'
import { readFile } from 'node:fs/promises'
import { join, resolve } from 'node:path'
import { WASI } from 'node:wasi'
import { pathToFileURL } from 'node:url'

const root = resolve(process.argv[2])
const { createSceneRuntime } = await import(pathToFileURL(join(root, 'scene-runtime.mjs')))
const module = await WebAssembly.compile(await readFile(join(root, 'freej-web.wasm')))
const makeRuntime = async () => createSceneRuntime(module, new WASI({ version: 'preview1', args: [], env: {} }))

const runtime = await makeRuntime()
const effects = runtime.effects()
assert.deepEqual(effects, JSON.parse(await readFile(join(root, 'effects.json'), 'utf8')))
assert.equal(effects.length, 172)
for (const kind of ['generator', 'filter', 'mixer2', 'mixer3'])
  assert(effects.some(effect => effect.kind === kind), kind)

runtime.load(`
function scene(frame, time) {
  const bg = frame.generator('onecol0r', { p1: [1, 0, 0] });
  const ink = frame.vector(g => {
    g.color(0x20b0a080);
    g.fillRect(0, 0, 8, 8);
  });
  const moving = time >= 1 ? frame.filter(bg, 'builtin:invert0r') : bg;
  return time >= 2 ? frame.mix('xfade0r', [bg, moving], {p1: 1}) : frame.over(moving, ink);
}
`, 16, 16)
const first = runtime.frame(0)
assert.deepEqual([...first.slice(0, 4)], [143, 88, 80, 255])
const pixel = (frame, x, y) => [...frame.slice((y * 16 + x) * 4, (y * 16 + x) * 4 + 4)]
assert.deepEqual(pixel(first, 15, 15), [255, 0, 0, 255])
assert.deepEqual(pixel(runtime.frame(1), 15, 15), [0, 255, 255, 255])
assert.deepEqual(pixel(runtime.frame(2), 15, 15), [0, 254, 254, 254])
assert.deepEqual(runtime.frame(0), first)

const bad = await makeRuntime()
assert.throws(() => bad.load('throw Error("scene failed to load")', 16, 16), /scene failed to load/)
const stale = await makeRuntime()
stale.load(`
let previous;
function scene(frame, time) {
  if (time) return previous;
  previous = frame.vector(g => g.fillRect(0, 0, 4, 4));
  return previous;
}
`, 16, 16)
stale.frame(0)
assert.throws(() => stale.frame(1), /layer from the current frame/)

const interactive = await makeRuntime()
interactive.load(`
function scene(frame) {
  const [down, click] = frame.pointerEvents;
  return frame.vector(g => {
    if (!down) return;
    if (down.type !== "pointerdown" || down.pointerType !== "touch" ||
        down.pointerId !== 3 || down.button !== 0 || down.buttons !== 1 ||
        click.type !== "click" || click.x !== 4.5 || click.y !== 8)
      throw Error("Unexpected pointer input");
    g.color(0xff0000ff);
    g.fillRect(click.x - 0.5, click.y, 3, 3);
  });
}
`, 16, 16)
const pointerFrame = interactive.frame(0, [
  { type: 'pointerdown', x: 4.5, y: 8, pointerType: 'touch', pointerId: 3, button: 0, buttons: 1 },
  { type: 'click', x: 4.5, y: 8, pointerType: 'touch', pointerId: 3, button: 0, buttons: 0 }
])
assert.deepEqual(pixel(pointerFrame, 5, 9), [255, 0, 0, 255])
assert.deepEqual(pixel(interactive.frame(1), 5, 9), [0, 0, 0, 0])

const emblem = await makeRuntime()
emblem.load(await readFile(join(root, 'examples/liquid-emblem.js'), 'utf8'), 160, 120)
const opening = emblem.frame(1.7)
assert.notDeepEqual(emblem.frame(4.5), opening)
assert.deepEqual(emblem.frame(10.7), opening)
console.log('PASS WASI scene API, 172 effects, parameters, compositing, filter changes, pointer input and emblem loop')
