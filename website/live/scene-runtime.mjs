import { ConsoleStdout, File, OpenFile, WASI } from '@bjorn3/browser_wasi_shim'

// The same scene contract runs in a browser worker and in Node's WASI host.
const shell = String.raw`
(() => {
  const createSvg = globalThis.__freejSvgCreate;
  const accessSvg = globalThis.__freejSvgAccess;
  const renderSvg = globalThis.__freejSvgNode;
  delete globalThis.__freejSvgCreate;
  delete globalThis.__freejSvgAccess;
  delete globalThis.__freejSvgNode;

  const assets = new WeakMap();
  const parts = new WeakMap();
  const assetRecord = asset => {
    const record = assets.get(asset);
    if (!record) throw TypeError("Expected an SVG asset from this scene");
    return record;
  };
  const readAsset = (asset, op, ...args) => accessSvg(assetRecord(asset).id, null, op, ...args);
  const partRecord = part => {
    const record = parts.get(part);
    if (!record) throw TypeError("Expected an SVG part from this scene");
    return record;
  };
  const readPart = (part, op, ...args) => {
    const { owner, slot } = partRecord(part);
    return accessSvg(owner.id, slot, op, ...args);
  };
  const selectPart = (owner, slot) => {
    if (slot === null) return null;
    if (!owner.parts.has(slot)) {
      const part = Object.freeze(Object.create(SvgPart.prototype));
      parts.set(part, { owner, slot });
      owner.parts.set(slot, part);
    }
    return owner.parts.get(slot);
  };
  const selectFromAsset = (asset, op, ...args) => {
    const owner = assetRecord(asset);
    return selectPart(owner, accessSvg(owner.id, null, op, ...args));
  };
  const attributeValue = value => {
    if (typeof value === "string" || Number.isFinite(value)) return String(value);
    throw TypeError("Expected an SVG attribute string or finite number");
  };

  class SvgPart {
    get parent() { return selectPart(partRecord(this).owner, readPart(this, "parent")); }
    get children() { return readPart(this, "children").map(slot => selectPart(partRecord(this).owner, slot)); }
    get kind() { return readPart(this, "kind"); }
    get id() { return readPart(this, "id"); }
    get data() { return readPart(this, "data"); }
    set data(value) { readPart(this, "setData", value); }
    getAttribute(name) { return readPart(this, "getAttribute", name); }
    hasAttribute(name) { return readPart(this, "hasAttribute", name); }
    supportsAttribute(name) { return readPart(this, "supportsAttribute", name); }
    setAttribute(name, value) { return readPart(this, "setAttribute", name, attributeValue(value)); }
    setAttributes(map) {
      if (!map || ![null, Object.prototype].includes(Object.getPrototypeOf(map)))
        throw TypeError("Expected an SVG attribute map");
      return readPart(this, "setAttributes",
        Object.entries(map).map(([name, value]) => [name, attributeValue(value)]));
    }
    setFill(paint) { return readPart(this, "setFill", paint); }
    setStroke(paint) { return readPart(this, "setStroke", paint); }
    setStrokeWidth(width) { return readPart(this, "setStrokeWidth", width); }
    setOpacity(opacity) { return readPart(this, "setOpacity", opacity); }
    setVisible(visible) { return readPart(this, "setVisible", visible); }
    localMatrix() { return readPart(this, "localMatrix"); }
    authoredMatrix() { return readPart(this, "authoredMatrix"); }
    parentMatrix() { return readPart(this, "parentMatrix"); }
    globalMatrix() { return readPart(this, "globalMatrix"); }
    setMatrix(a, b, c, d, e, f) { return readPart(this, "setMatrix", a, b, c, d, e, f); }
    translate(x, y) { return readPart(this, "translate", x, y); }
    rotate(degrees, cx = 0, cy = 0) { return readPart(this, "rotate", degrees, cx, cy); }
    scale(x, y) { return readPart(this, "scale", x, y); }
    shear(x, y) { return readPart(this, "shear", x, y); }
    resetToAuthoredTransform() { return readPart(this, "resetToAuthoredTransform"); }
    bounds(space = "element") { return readPart(this, "bounds", space); }
    renderElement(width, height, fit = "contain") { return readPart(this, "renderElement", width, height, fit); }
  }

  globalThis.SvgAsset = class SvgAsset {
    constructor(xml) { assets.set(this, { id: createSvg(xml), parts: new Map() }); }
    get root() { return selectFromAsset(this, "root"); }
    byId(id) { return selectFromAsset(this, "byId", id); }
    query(selector) { return selectFromAsset(this, "query", selector); }
    queryAll(selector) {
      const owner = assetRecord(this);
      return accessSvg(owner.id, null, "queryAll", selector).map(slot => selectPart(owner, slot));
    }
    applyStyleSheet(css) { return readAsset(this, "applyStyleSheet", css); }
    viewportPoint(x, y) { return readAsset(this, "viewportPoint", x, y); }
    hitTest(x, y) { return selectFromAsset(this, "hitTest", x, y); }
    hitTestPixels(x, y) { return selectFromAsset(this, "hitTestPixels", x, y); }
    stats() { return readAsset(this, "stats"); }
  };

globalThis.__freejRender = function(time, width, height, input) {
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
    svg(asset) { return layer(renderSvg(assetRecord(asset).id)); },
    generator(id, controls = {}) { return effect(id, [], controls); },
    filter(input, id, controls = {}) { return effect(id, [input], controls); },
    mix(id, layers, controls = {}) { return effect(id, layers, controls); },
    over(background, foreground, opacity = 1) {
      return layer(__freejOver(layerId(background), layerId(foreground), opacity));
    }
  });
  return layerId(globalThis.scene(frame, time));
};
})();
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
      const script = encoder.encode(shell + '\n' + source +
        '\n;if (typeof globalThis.scene !== "function") throw Error("Define a scene(frame, seconds) function");')
      if (size) throw new Error('Close the current scene before loading.')
      try {
        if (!wasm.freej_init(width, height)) throw new Error(text(wasm.freej_error()))
        const offset = wasm.freej_source(script.length)
        if (!offset) throw new RangeError('Scene source exceeds the 2 MiB limit.')
        new Uint8Array(wasm.memory.buffer, offset, script.length).set(script)
        if (!wasm.freej_load()) throw new Error(text(wasm.freej_error()))
      } catch (error) {
        wasm.freej_close()
        throw error
      }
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
    },
    close() {
      wasm.freej_close()
      size = 0
    }
  }
}
