import { readFile, writeFile } from 'node:fs/promises'
import { WASI } from 'node:wasi'
import { createSceneRuntime } from '../scene-runtime.mjs'

const [input = new URL('./scene.js', import.meta.url), output = 'frame.rgba', time = '1.25'] = process.argv.slice(2)
const width = 320, height = 192
const wasm = await WebAssembly.compile(await readFile(new URL('../freej-web.wasm', import.meta.url)))
const runtime = await createSceneRuntime(wasm, new WASI({ version: 'preview1', args: [], env: {} }))
runtime.load(await readFile(input, 'utf8'), width, height)
await writeFile(output, runtime.frame(Number(time)))
console.log(`Rendered ${width} × ${height} straight RGBA to ${output}`)
