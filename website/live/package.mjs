import { cp, mkdir, readFile, writeFile } from 'node:fs/promises'
import { basename, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { WASI } from 'node:wasi'
import { build } from 'esbuild'
import { createSceneRuntime } from './scene-runtime.mjs'

const [input, output] = process.argv.slice(2)
if (!input || !output) throw new Error('Usage: node live/package.mjs FREEJ.wasm OUTPUT_DIRECTORY')
const source = fileURLToPath(new URL('.', import.meta.url))
const outdir = resolve(output)
await mkdir(outdir, { recursive: true })
const wasm = await readFile(input)
const module = await WebAssembly.compile(wasm)
const runtime = await createSceneRuntime(module, new WASI({ version: 'preview1', args: [], env: {} }))
const effects = runtime.effects()
if (effects.length !== 172 || new Set(effects.map(effect => effect.id)).size !== 172 ||
    ['facebl0r', 'facedetect', 'shadert0y'].some(id => effects.some(effect => effect.id === id)))
  throw new Error('Unexpected CPU frei0r inventory.')

await build({
  entryPoints: ['player', 'worker', 'scene-runtime'].map(name => join(source, name + '.mjs')),
  outdir,
  outExtension: { '.js': '.mjs' },
  bundle: true,
  format: 'esm',
  platform: 'browser',
  legalComments: 'eof',
  logLevel: 'warning'
})
await writeFile(join(outdir, 'freej-web.wasm'), wasm)
await cp(join(source, 'examples'), join(outdir, 'examples'), { recursive: true })
const artwork = await readFile(join(source, 'examples/bolt-washer.svg'), 'utf8')
const svgScene = await readFile(join(source, 'examples/retained-svg.js'), 'utf8')
await writeFile(join(outdir, 'examples/retained-svg.js'),
  'const artwork = ' + JSON.stringify(artwork) + '\n' + svgScene)
await cp(new URL('../../.agents/skills/freej/references/svg.md', import.meta.url),
  join(outdir, 'svg-reference.md'))
const emblem = await readFile(new URL('../../tests/show-replay/liquid-emblem-live.js', import.meta.url), 'utf8')
await writeFile(join(outdir, 'examples/liquid-emblem.js'),
  'const LIQUID_EMBLEM_REPLAY = true;\n' + emblem + `
let emblemPainter;
function scene(frame, seconds) {
    emblemPainter ??= liquidEmblem(frame.width, frame.height);
    let output = frame.vector(g => emblemPainter(g, seconds));
    const passes = Math.floor(seconds % 9 / 3);
    for (let i = 0; i < passes; i++) output = frame.filter(output, 'invert0r');
    return output;
}
`)
const cell = value => String(value).replaceAll('|', '\\|').replace(/\s+/g, ' ')
const registry = effects.map(effect => {
  const title = '### `' + effect.id + '` · ' + cell(effect.name)
  const summary = effect.kind + '. ' + cell(effect.description)
  if (effect.parameters.length === 0) return [title, '', summary, '', 'This effect has no controls.'].join('\n')
  return [title, '', summary, '',
    '| Control | Name | Type | Description |', '| --- | --- | --- | --- |',
    ...effect.parameters.map(p => '| `' + p.id + '` | ' +
      [p.name, p.type, p.description].map(cell).join(' | ') + ' |')
  ].join('\n')
}).join('\n\n')
const readme = await readFile(join(source, 'README.md'), 'utf8')
await writeFile(join(outdir, 'README.md'), readme.trimEnd() + '\n\n## frei0r effects\n\n' + registry + '\n')
await writeFile(join(outdir, 'effects.json'), JSON.stringify(effects, null, 2) + '\n')
await cp(join(source, '../../COPYING'), join(outdir, 'COPYING'))
for (const name of ['LICENSE-APACHE', 'LICENSE-MIT']) {
  await cp(join(source, '../node_modules/@bjorn3/browser_wasi_shim', name),
           join(outdir, 'browser_wasi_shim-' + basename(name)))
}
