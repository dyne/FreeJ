import { ConsoleStdout, File, OpenFile, WASI } from '@bjorn3/browser_wasi_shim'

// The same scene contract runs in a browser worker and in Node's WASI host.
const shell = String.raw`
function __freejRender(time, width, height, input) {
  const ops = [
    "clear","color","beginPath","moveTo","lineTo","quadraticCurveTo","bezierCurveTo",
    "closePath","rect","arc","fill","stroke","fillRect","circle_fill","translate",
    "scale","rotate","save","restore","setFillRule","setLineWidth","setLineCap",
    "push_color","pop_color","trimStroke","setLineJoin","setMiterLimit","setLineDash",
    "setDashOffset","transform","clip","beginGroup","endGroup","beginMask","endMask",
    "beginLinearGradient","beginRadialGradient","addGradientStop","useGradient","erase","blurMask"
  ];
  const layers = new WeakMap();
  const layer = id => {
    const handle = Object.freeze({});
    layers.set(handle, id);
    return handle;
  };
  const layerId = handle => {
    const id = layers.get(handle);
    if (id === undefined) throw Error("Expected a layer from the current frame");
    return id;
  };
  const effect = (id, inputs, controls) =>
    layer(__freejEffect(id.startsWith("builtin:") ? id.slice(8) : id,
                        inputs.map(layerId), Object.entries(controls)));
  const frame = Object.freeze({
    width, height,
    pointerEvents: input === undefined ? [] : JSON.parse(input),
    vector(draw) {
      const commands = [];
      const g = Object.fromEntries(ops.map(name => [name, (...args) => {
        if (commands.length === 65536) throw Error("too many vector commands");
        commands.push([name, ...args]);
      }]));
      const result = draw(g);
      if (result && typeof result.then === "function") throw Error("vector callbacks must be synchronous");
      return layer(__freejVector(commands));
    },
    generator(id, controls = {}) { return effect(id, [], controls); },
    filter(input, id, controls = {}) { return effect(id, [input], controls); },
    mix(id, layers, controls = {}) { return effect(id, layers, controls); },
    over(background, foreground, opacity = 1) {
      return layer(__freejOver(layerId(background), layerId(foreground), opacity));
    }
  });
  return layerId(globalThis.scene(frame, time));
}
`

const decoder = new TextDecoder()
const encoder = new TextEncoder()

export async function createSceneRuntime(module, host) {
  const wasi = host ?? new WASI([], [], [
    new OpenFile(new File(new Uint8Array())),
    ConsoleStdout.lineBuffered(console.log),
    ConsoleStdout.lineBuffered(console.error)
  ])
  const instance = await WebAssembly.instantiate(module, wasi.getImportObject?.() ?? {
    wasi_snapshot_preview1: wasi.wasiImport
  })
  wasi.initialize(instance)
  const wasm = instance.exports
  let size = 0

  function text(offset) {
    const bytes = new Uint8Array(wasm.memory.buffer)
    return decoder.decode(bytes.subarray(offset, bytes.indexOf(0, offset)))
  }

  return {
    effects() { return JSON.parse(text(wasm.freej_inventory())) },
    load(source, width, height) {
      if (!Number.isInteger(width) || !Number.isInteger(height) ||
          width < 8 || height < 8 || width > 1024 || height > 1024 ||
          width % 8 || height % 8)
        throw new RangeError('Canvas dimensions must be multiples of 8 between 8 and 1024.')
      if (typeof source !== 'string') throw new TypeError('Expected JavaScript scene source.')
      if (!wasm.freej_init(width, height)) throw new Error(text(wasm.freej_error()))
      const script = encoder.encode(shell + '\n' + source +
        '\n;if (typeof globalThis.scene !== "function") throw Error("Define a scene(frame, seconds) function");')
      const offset = wasm.freej_source(script.length)
      if (!offset) throw new RangeError('Scene source exceeds the 2 MiB limit.')
      new Uint8Array(wasm.memory.buffer, offset, script.length).set(script)
      if (!wasm.freej_load()) throw new Error(text(wasm.freej_error()))
      size = width * height * 4
    },
    frame(seconds, pointerEvents = []) {
      if (!size) throw new Error('Load a scene before drawing.')
      if (!Number.isFinite(seconds)) throw new TypeError('Expected a finite scene time.')
      let offset
      if (pointerEvents.length) {
        const input = encoder.encode(JSON.stringify(pointerEvents))
        const address = wasm.freej_source(input.length)
        if (!address) throw new RangeError('Pointer input exceeds the 2 MiB limit.')
        new Uint8Array(wasm.memory.buffer, address, input.length).set(input)
        offset = wasm.freej_frame_input(seconds)
      } else {
        offset = wasm.freej_frame(seconds)
      }
      if (!offset) throw new Error(text(wasm.freej_error()))
      return new Uint8ClampedArray(wasm.memory.buffer, offset, size).slice()
    }
  }
}
