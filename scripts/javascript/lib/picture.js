/* Explicit frame operations shared with freej-edit's IDs, pN controls and order.
 * include("lib/picture.js"); See doc/scripting-picture.md for clocks and scope.
 */
var Picture = (function () {
    "use strict";
    var inventory;
    function catalog() { return inventory || (inventory = picture_catalog()); }
    function descriptor(id) {
        var found = catalog().effects.filter(function (row) { return row.id === id; });
        if (found.length !== 1) throw new Error("unknown stable plugin ID: " + id);
        return found[0];
    }
    function seconds(clock) {
        if (clock && typeof clock === "object") {
            if (!Number.isSafeInteger(clock.frame) || clock.frame < 0 || !clock.cadence ||
                !Number.isSafeInteger(clock.cadence.num) || clock.cadence.num < 1 ||
                !Number.isSafeInteger(clock.cadence.den) || clock.cadence.den < 1)
                throw new Error("frame clock requires nonnegative frame and positive rational cadence");
            clock = clock.frame * clock.cadence.den / clock.cadence.num;
        }
        if (typeof clock !== "number" || !Number.isFinite(clock) || clock < 0)
            throw new Error("clock must be finite nonnegative seconds");
        return clock;
    }
    function at(t) {
        if (!t || !Number.isSafeInteger(t.num) || t.num < 0 || !Number.isSafeInteger(t.den) || t.den < 1)
            throw new Error("key time requires nonnegative rational seconds");
        return t.num / t.den;
    }
    function normalized(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || value < 0 || value > 1)
            throw new Error("progress must be a normalized number in [0,1]");
        return value;
    }
    function ratio(time, begin, end, clock) {
        if (!clock || typeof clock !== "object") return (time - at(begin)) / (at(end) - at(begin));
        var tn = BigInt(clock.frame) * BigInt(clock.cadence.den), td = BigInt(clock.cadence.num);
        var an = BigInt(begin.num), ad = BigInt(begin.den), bn = BigInt(end.num), bd = BigInt(end.den);
        var n = (tn * ad - an * td) * bd, d = td * (bn * ad - an * bd);
        function gcd(a, b) { return b ? gcd(b, a % b) : a; }
        var common = gcd(n < 0n ? -n : n, d);
        return Number(n / common) / Number(d / common);
    }
    function control(value, time, clock) {
        if (typeof value === "function") return value(time, clock);
        if (!value || Array.isArray(value) || typeof value !== "object") return value;
        if (!Array.isArray(value.keys) || ["hold", "linear", "ease-in-out"].indexOf(value.interpolation) < 0)
            throw new Error("control requires value, interpolation and ordered keys");
        if (value.interpolation !== "hold" && (typeof value.value !== "number" ||
                value.keys.some(function (key) { return typeof key.value !== "number"; })))
            throw new Error("only numeric controls permit interpolated keys");
        var result = value.value, previous = null;
        value.keys.forEach(function (key) {
            var tick = at(key.at);
            if (previous && tick <= at(previous.at)) throw new Error("keys must have strictly increasing times");
            previous = key;
        });
        previous = null;
        for (var i = 0; i < value.keys.length; ++i) {
            var key = value.keys[i], tick = at(key.at);
            if (time < tick) {
                if (!previous || value.interpolation === "hold") return result;
                if (typeof result !== "number" || typeof key.value !== "number")
                    throw new Error("only numeric controls permit interpolated keys");
                var p = ratio(time, previous.at, key.at, clock);
                if (value.interpolation === "ease-in-out") p = p * p * (3 - 2 * p);
                return result + (key.value - result) * p;
            }
            result = key.value; previous = key;
        }
        return result;
    }
    function values(params, time, clock) {
        var out = {};
        Object.keys(params).forEach(function (key) { out[key] = control(params[key], time, clock); });
        return out;
    }
    function savedControls(params) {
        var out = {};
        Object.keys(params).forEach(function (key) {
            var value = params[key];
            if (typeof value === "function") throw new Error("live fader has no saved expansion; supply keyframes");
            out[key] = value && !Array.isArray(value) && typeof value === "object" ?
                value : {value: value, interpolation: "hold", keys: []};
        });
        return out;
    }
    function unwrap(value) { return value instanceof Node ? value.native : value; }
    function Node(id, inputs, params) {
        this.id = id; this.inputs = inputs.slice(); this.params = params || {};
        this.native = picture_create(id, JSON.stringify(values(this.params, 0)), inputs.map(unwrap));
        this.disposed = false; this.screen = null;
    }
    Node.prototype.update = function (time, visited, clock) {
        if (this.disposed) throw new Error("disposed picture operation; create a new node to re-enter");
        if (visited.indexOf(this) >= 0) return;
        visited.push(this);
        this.inputs.forEach(function (input) { if (input instanceof Node) input.update(time, visited, clock); });
        picture_update(this.native, JSON.stringify(values(this.params, time, clock)));
    };
    Node.prototype.sample = function (clock) {
        var time = seconds(clock); this.update(time, [], clock);
        return picture_sample(this.native, time);
    };
    Node.prototype.render = function (screen, clock) {
        var time = seconds(clock); this.update(time, [], clock);
        picture_sample(this.native, time, screen);
        if (this.screen && this.screen !== screen) picture_clear(this.screen, this.native);
        this.screen = screen; return this;
    };
    Node.prototype.set = function (params) { this.params = params; return this; };
    Node.prototype.reset = function () {
        if (this.disposed) throw new Error("disposed picture operation; create a new node to re-enter");
        picture_update(this.native, undefined); return this;
    };
    Node.prototype.dispose = function () {
        if (this.disposed) return;
        if (this.screen) picture_clear(this.screen, this.native);
        picture_update(this.native, null);
        this.inputs = []; this.params = {}; this.screen = null; this.disposed = true;
    };
    function filter(target, id, params) {
        if (descriptor(id).plugin_type !== "filter") throw new Error("filter requires a one-input filter: " + id);
        return new Node(id, [target], params);
    }
    function mix(id, inputs, params) {
        var kind = descriptor(id).plugin_type;
        if (kind !== "mixer2" && kind !== "mixer3") throw new Error("mix requires a mixer: " + id);
        return new Node(id, inputs, params);
    }
    var styles = {dissolve: "xfade0r", wipe: "sleid0r_wipe-left", push: "sleid0r_push-left"};
    ["wipe", "push"].forEach(function (type) {
        ["left", "right", "up", "down"].forEach(function (direction) {
            styles[type + "-" + direction] = "sleid0r_" + type + "-" + direction;
        });
    });
    function style(name) {
        if (!Object.prototype.hasOwnProperty.call(styles, name)) throw new Error("unknown transition style: " + name);
        var id = "builtin:" + styles[name], d = descriptor(id);
        if (d.plugin_type !== "mixer2" || !d.parameters.some(function (p) { return p.id === "p1" && p.type === "number"; }))
            throw new Error("transition dependency lacks numeric p1: " + id);
        return id;
    }
    function transition(from, to, options) {
        var progress = options.progress, id = style(options.style || "dissolve");
        var node = mix(id, [from, to], {p1: function (time, clock) { return normalized(control(progress, time, clock)); }});
        node.progress = function (value) { progress = value; return node; };
        return node;
    }
    function placement(id, plugin, params, clock) {
        descriptor(plugin);
        var result = {id: id, plugin: plugin, bypass: false, parameters: savedControls(params || {})};
        if (clock !== undefined) {
            if (clock !== "local" && clock !== "project") throw new Error("expected local or project clock");
            result.clock = clock;
        }
        return result;
    }
    function savedTransition(id, outgoing, incoming, options) {
        return {id: id, outgoing: outgoing, incoming: incoming, inputs: [outgoing, incoming],
            plugin: style(options.style || "dissolve"), parameters: {}, overlap: options.overlap,
            progress: {parameter: "p1", from: normalized(options.from === undefined ? 0 : options.from),
                to: normalized(options.to === undefined ? 1 : options.to)}, easing: options.easing || "linear"};
    }
    return {catalog: catalog, filter: filter, mix: mix, transition: transition,
        placement: placement, savedTransition: savedTransition, seconds: seconds,
        valueAt: function (value, clock) { return control(value, seconds(clock), clock); }};
}());
