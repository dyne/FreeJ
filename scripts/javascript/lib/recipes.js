/* Include picture.js first. The same graph table drives live and L4 authoring. */
var PictureRecipes = (function () {
    "use strict";
    function ref(control, index, scale, offset) {
        return {control: control, index: index, scale: scale === undefined ? 1 : scale, offset: offset || 0};
    }
    function curve(id, input, channel, low, high) {
        return {id: id, plugin: "builtin:curves", inputs: [input], parameters:
            {p1: channel / 10, p2: false, p4: .2, p7: 0, p8: low, p9: 1, p10: high}};
    }
    var solid = [curve("solid-r", "A", 0, ref("color", 0), ref("color", 0)),
        curve("solid-g", "solid-r", 1, ref("color", 1), ref("color", 1)),
        curve("solid-b", "solid-g", 2, ref("color", 2), ref("color", 2)),
        curve("solid", "solid-b", 3, 1, 1)];
    var table = {
        dipToColor: {inputs: ["A", "B"], defaults: {color: [0,0,0], progress: 0},
            ranges: {color: "three normalized RGB components", progress: "normalized constant, fader or numeric control"},
            contexts: ["live layer/result/screen inputs", "saved aligned whole clips, odd frame count >=3"],
            nodes: solid.concat([
                {id: "to-color", plugin: "builtin:blend", inputs: ["A", "solid"], parameters: {p1: ref("progress", null, 2)}},
                {id: "result", plugin: "builtin:blend", inputs: ["to-color", "B"], parameters: {p1: ref("progress", null, 2, -1)}}]),
            segments: [{mix: "to-color", inputs: ["A", "solid"], from: 0, to: .5},
                {mix: "result", inputs: ["solid", "B"], from: .5, to: 1}]},
        softBackdrop: {inputs: ["background", "foreground"], defaults: {softness: .05, dim: .35},
            ranges: {softness: [0,1], dim: [0,1]},
            contexts: ["live full-canvas inputs", "saved aligned clips; foreground transform/matte remains upstream"],
            nodes: [{id: "blur", plugin: "builtin:squareblur", inputs: ["background"], parameters: {p1: ref("softness")}},
                {id: "dim", plugin: "builtin:brightness", inputs: ["blur"], parameters: {p1: ref("dim", null, -.5, .5)}},
                {id: "result", plugin: "builtin:cairoblend", inputs: ["dim", "foreground"], parameters: {p1: 1, p2: "normal"}}]},
        duotonePrint: {inputs: ["target"], defaults: {ink: [.08,.12,.2], paper: [.95,.9,.75], contrast: .5},
            ranges: {ink: "three normalized RGB components", paper: "three normalized RGB components", contrast: [0,1]},
            contexts: ["live layer/result/screen target", "L4 clip/track/master ordered filter chain"],
            nodes: [{id: "luma", plugin: "builtin:luminance", inputs: ["target"], parameters: {}},
                {id: "contrast", plugin: "builtin:contrast0r", inputs: ["luma"], parameters: {p1: ref("contrast")}},
                curve("ink-r", "contrast", 0, ref("ink", 0), ref("paper", 0)),
                curve("ink-g", "ink-r", 1, ref("ink", 1), ref("paper", 1)),
                curve("result", "ink-g", 2, ref("ink", 2), ref("paper", 2))]}
    };
    function copy(value) { return JSON.parse(JSON.stringify(value)); }
    function number(value, name) {
        if (typeof value !== "number" || !Number.isFinite(value) || value < 0 || value > 1)
            throw new Error(name + " must be in [0,1]");
        return value;
    }
    function time(q) {
        if (!q || !Number.isSafeInteger(q.num) || q.num < 0 || !Number.isSafeInteger(q.den) || q.den < 1)
            throw new Error("expected nonnegative rational time");
        return q.num / q.den;
    }
    function progress(value, t, clock) {
        if (typeof value === "function") return number(value(t, clock), "progress");
        if (typeof value === "number") return number(value, "progress");
        if (!value || value.interpolation !== "linear" || !Array.isArray(value.keys))
            throw new Error("recipe progress requires linear numeric keys");
        var result = number(value.value, "progress"), previous = null;
        value.keys.forEach(function (key) {
            number(key.value, "progress");
            if (previous && time(key.at) <= time(previous.at)) throw new Error("progress keys must be ordered");
            previous = key;
        });
        return number(Picture.valueAt(value, clock === undefined ? t : clock), "progress");
    }
    function expand(name, supplied, catalog) {
        if (!Object.prototype.hasOwnProperty.call(table, name)) throw new Error("unknown recipe: " + name);
        var recipe = table[name];
        var controls = copy(recipe.defaults); supplied = supplied || {};
        Object.keys(supplied).forEach(function (key) {
            if (!Object.prototype.hasOwnProperty.call(controls, key)) throw new Error("unknown recipe control: " + key);
            controls[key] = supplied[key];
        });
        Object.keys(controls).forEach(function (key) {
            var value = controls[key];
            if (key === "progress") { progress(value, 0); return; }
            if (Array.isArray(recipe.defaults[key])) {
                if (!Array.isArray(value) || value.length !== 3) throw new Error(key + " requires RGB components");
                value.forEach(function (v) { number(v, key); }); controls[key] = value.slice();
            } else number(value, key);
        });
        var nodes = copy(recipe.nodes), rows = (catalog || Picture.catalog()).effects;
        nodes.forEach(function (node) {
            var row = rows.filter(function (r) { return r.id === node.plugin; })[0];
            if (!row) throw new Error("missing recipe dependency: " + node.plugin);
            if (row.plugin_type !== (node.inputs.length === 1 ? "filter" : "mixer2"))
                throw new Error("wrong recipe dependency kind: " + node.plugin);
            Object.keys(node.parameters).forEach(function (p) {
                var type = typeof node.parameters[p] === "object" ? "number" : typeof node.parameters[p];
                if (!row.parameters.some(function (r) { return r.id === p && r.type === type; }))
                    throw new Error("missing recipe dependency control: " + node.plugin + "/" + p);
            });
        });
        return {version: 1, recipe: name, controls: controls, inputs: recipe.inputs.slice(), nodes: nodes,
            segments: recipe.segments ? copy(recipe.segments) : []};
    }
    function resolve(value, expansion, t, clock) {
        if (!value || typeof value !== "object") return value;
        var result = expansion.controls[value.control];
        // A timed dip has an exact midpoint knot. Evaluating each affine stage
        // at its own rational knots avoids cancellation in 2*progress-1.
        if (value.control === "progress" && result && typeof result === "object" &&
                result.value === 0 && result.keys.length === 2 && result.keys[0].value === 0 && result.keys[1].value === 1) {
            var a = result.keys[0].at, b = result.keys[1].at;
            var middle = q(a.num * b.den + b.num * a.den, 2 * a.den * b.den);
            return Picture.valueAt({value: 0, interpolation: "linear", keys: [{at: a, value: 0},
                {at: middle, value: value.offset === 0 ? 1 : 0}, {at: b, value: 1}]}, clock === undefined ? t : clock);
        }
        result = value.control === "progress" ? progress(result, t, clock) :
            value.index === null || value.index === undefined ? result : result[value.index];
        return Math.max(0, Math.min(1, result * value.scale + value.offset));
    }
    function parameters(node, expansion, t) {
        var result = {};
        Object.keys(node.parameters).forEach(function (key) { result[key] = resolve(node.parameters[key], expansion, t); });
        return result;
    }
    function checked(expansion) {
        var current = expand(expansion.recipe, expansion.controls);
        if (expansion.version !== current.version || ["inputs", "nodes", "segments"].some(function (key) {
                return JSON.stringify(expansion[key]) !== JSON.stringify(current[key]);
            })) throw new Error("recipe expansion differs from the shared table; regenerate explicitly");
        return current;
    }
    function build(expansion, inputs) {
        // Recheck the running catalog even when expansion came from a saved JSON file.
        expansion = checked(expansion);
        var results = {}, owned = [];
        expansion.inputs.forEach(function (name) { if (!inputs[name]) throw new Error("missing recipe input: " + name); results[name] = inputs[name]; });
        expansion.nodes.forEach(function (node) {
            var params = {};
            Object.keys(node.parameters).forEach(function (key) { params[key] = function (t, clock) { return resolve(node.parameters[key], expansion, t, clock); }; });
            var frames = node.inputs.map(function (id) { return results[id]; });
            var result = frames.length === 1 ? Picture.filter(frames[0], node.plugin, params) : Picture.mix(node.plugin, frames, params);
            results[node.id] = result; owned.push(result);
        });
        var result = results.result, dispose = result.dispose;
        result.dispose = function () {
            if (result.disposed) return;
            dispose.call(result);
            owned.slice(0, -1).reverse().forEach(function (node) { node.dispose(); });
        };
        result.expansion = expansion;
        if (expansion.recipe === "dipToColor") result.progress = function (value) {
            progress(value, 0); expansion.controls.progress = value; return result;
        };
        return result;
    }
    function q(num, den) {
        if (!Number.isSafeInteger(num) || !Number.isSafeInteger(den) || den < 1)
            throw new Error("recipe time exceeds exact integer range");
        function gcd(a, b) { return b ? gcd(b, a % b) : a; }
        var d = gcd(Math.abs(num), den); return {num: num / d, den: den / d};
    }
    function add(a, b) { return q(a.num * b.den + b.num * a.den, a.den * b.den); }
    function subtract(a, b) { return q(a.num * b.den - b.num * a.den, a.den * b.den); }
    function tick(frame, cadence) { return q(frame * cadence.den, cadence.num); }
    function timedProgress(first, frames, cadence) {
        Picture.seconds({frame: first, cadence: cadence});
        if (!Number.isSafeInteger(frames) || frames < 3 || frames % 2 !== 1) throw new Error("dip requires an odd frame count >=3");
        return {value: 0, interpolation: "linear", keys: [{at: tick(first, cadence), value: 0}, {at: tick(first + frames - 1, cadence), value: 1}]};
    }
    function filters(expansion, input, output, prefix, clock) {
        expansion = checked(expansion);
        var selected = [], byId = {};
        expansion.nodes.forEach(function (node) { byId[node.id] = node; });
        function visit(id) {
            if (id === input) return;
            var node = byId[id];
            if (!node || node.inputs.length !== 1) throw new Error("saved filter path requires one explicit source");
            visit(node.inputs[0]); selected.push(node);
        }
        visit(output);
        return selected.map(function (node) { return Picture.placement(prefix + "-" + node.id, node.plugin, parameters(node, expansion, 0), clock); });
    }
    function lower(expansion, project, bindings, context) {
        expansion = checked(expansion);
        var doc = copy(project), first = context.firstFrame || 0, frames = context.frames;
        Picture.seconds({frame: first, cadence: doc.cadence});
        if (!Number.isSafeInteger(frames) || frames < 1) throw new Error("saved recipe requires a positive frame count");
        var start = tick(first, doc.cadence), end = tick(first + frames, doc.cadence), prefix = context.id;
        if (typeof prefix !== "string" || !prefix) throw new Error("saved recipe requires a stable occurrence prefix");
        var sources = {};
        expansion.inputs.forEach(function (name) {
            var clip = doc.clips.filter(function (c) { return c.id === bindings[name]; })[0];
            var track = clip && doc.tracks.filter(function (t) { return t.id === clip.track; })[0];
            if (!track || track.kind !== "video") throw new Error("saved recipe input must be a video occurrence: " + name);
            if (!clip || clip.range.unit !== "time" || time(clip.at) !== time(start) ||
                    time(add(clip.at, subtract(clip.range.end, clip.range.start))) !== time(end))
                throw new Error("saved recipe inputs must be aligned whole time-range video clips");
            if ((clip.effects || []).length || (clip.transform && clip.transform.controls &&
                    Object.keys(clip.transform.controls).some(function (key) { return clip.transform.controls[key].keys.length; })))
                throw new Error("saved recipe requires unautomated source templates; place existing scoped processing explicitly");
            sources[name] = clip;
        });
        var ids = Object.keys(sources).map(function (name) { return sources[name].id; });
        if (new Set(ids).size !== ids.length) throw new Error("saved recipe inputs must be distinct occurrences");
        ["transitions", "composites"].forEach(function (key) {
            if ((doc[key] || []).some(function (m) { return m.inputs.some(function (id) { return ids.indexOf(id) >= 0; }); }))
                throw new Error("source occurrence already belongs to a saved mixer");
        });
        function composite(node, inputIds, begin, finish, suffix, params) {
            if (inputIds.some(function (id) { return doc.clips.filter(function (c) { return c.id === id; })[0].track !== sources[expansion.inputs[0]].track; }))
                throw new Error("saved mixer inputs must share one video track");
            return {id: prefix + suffix, plugin: node.plugin, inputs: inputIds, at: begin, duration: subtract(finish, begin),
                parameters: params || Object.fromEntries(Object.entries(parameters(node, expansion, 0)).map(function (entry) {
                    return [entry[0], {value: entry[1], interpolation: "hold", keys: []}]; }))};
        }
        var last = expansion.nodes[expansion.nodes.length - 1];
        if (expansion.recipe === "duotonePrint") {
            sources.target.effects = filters(expansion, "target", "result", prefix, "local"); return doc;
        }
        doc.composites = doc.composites || [];
        if (expansion.recipe === "softBackdrop") {
            sources.background.effects = filters(expansion, "background", "dim", prefix, "local");
            doc.composites.push(composite(last, [sources.background.id, sources.foreground.id], start, end, "-over")); return doc;
        }
        var expected = timedProgress(first, frames, doc.cadence);
        if (JSON.stringify(expansion.controls.progress) !== JSON.stringify(expected))
            throw new Error("saved dip progress must equal timedProgress(firstFrame,frames,cadence)");
        [sources.A, sources.B].forEach(function (clip) {
            var t = clip.transform;
            if (!t || t.fit !== "fill" || t.rotation || t.crop || t.controls && Object.keys(t.controls).length)
                throw new Error("saved dip requires full-canvas fill sources without transformed bounds");
            if (time(clip.fade_in) || time(clip.fade_out)) throw new Error("saved dip requires unfaded source templates");
        });
        var middle = tick(first + (frames - 1) / 2, doc.cadence);
        doc.clips = doc.clips.filter(function (c) { return ids.indexOf(c.id) < 0; });
        function clone(source, begin, finish, id, solidFrame) {
            var clip = copy(source), offset = subtract(begin, source.at);
            clip.id = prefix + id; clip.at = begin; clip.range.start = add(source.range.start, offset);
            clip.range.end = add(clip.range.start, subtract(finish, begin));
            clip.effects = solidFrame ? filters(expansion, "A", "solid", clip.id, "local") : [];
            doc.clips.push(clip); return clip.id;
        }
        // Blend's exact endpoints eliminate the inactive live stage. Distinct
        // clip occurrences preserve per-placement state in the saved segments.
        expansion.segments.forEach(function (segment, index) {
            var begin = index ? middle : start, finish = index ? end : middle;
            var inputs = segment.inputs.map(function (id, n) { return clone(id === "B" ? sources.B : sources.A,
                begin, finish, "-" + index + "-" + n, id === "solid"); });
            var node = expansion.nodes.filter(function (n) { return n.id === segment.mix; })[0];
            var lastSample = tick(first + frames - 1, doc.cadence);
            var a = parameters(node, expansion, time(begin)).p1;
            var b = parameters(node, expansion, time(index ? lastSample : middle)).p1;
            var p = {p1: {value: a, interpolation: "linear", keys: [{at: begin, value: a}, {at: index ? lastSample : middle, value: b}]}};
            doc.composites.push(composite(node, inputs, begin, finish, "-segment-" + index, p));
        });
        return doc;
    }
    return {describe: function () { return copy(table); }, expand: expand, build: build, lower: lower,
        filters: filters, timedProgress: timedProgress,
        dipToColor: function (A, B, color = [0,0,0], p = 0) { return build(expand("dipToColor", {color: color, progress: p}), {A: A, B: B}); },
        softBackdrop: function (background, foreground, softness = .05, dim = .35) { return build(expand("softBackdrop", {softness: softness, dim: dim}), {background: background, foreground: foreground}); },
        duotonePrint: function (target, ink = [.08,.12,.2], paper = [.95,.9,.75], contrast = .5) { return build(expand("duotonePrint", {ink: ink, paper: paper, contrast: contrast}), {target: target}); }};
}());
