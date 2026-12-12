function check(value, why) { if (!value) throw Error(why); }
function throws(callback, pattern) {
    try { callback(); } catch (error) { check(pattern.test(String(error)), String(error)); return; }
    throw Error('expected ' + pattern);
}
for (const value of [0, -1, 1.5, 8193, NaN, Infinity, '128', {}, 1n])
    throws(() => new BlenderLayer(value, 96), /dimensions|number/);
var deck = new BlenderLayer(128, 96);
check(deck instanceof BlenderLayer && deck instanceof Layer, 'normal Layer inheritance');
throws(() => deck.open.call({}, 'native.glb'), /BlenderLayer/);
for (const method of ['parts', 'clips', 'cameras', 'play', 'pause'])
    throws(() => deck[method](), /closed/);
throws(() => deck.seek(0), /closed/);
throws(() => deck.open('native.glb\0ignored'), /null character/);
check(deck.open('native.glb'), 'open real baked Blender scene');
var automatic = new Layer('native.glb');
check(automatic instanceof BlenderLayer && automatic.parts().length === 4, 'generic file wrapper preserves Blender class');
automatic.close();
deck.name = 'blender-js';
var parts = deck.parts(), clips = deck.clips(), cameras = deck.cameras();
check(parts.length === 4 && clips.length === 1 && cameras.length === 1, 'source inventory');
check(parts[0].name === 'AccentLeft' && clips[0].duration === 1, 'author names and seconds');
var accent = parts[0].id;
check(deck.selectClip(clips[0].name) && deck.selectCamera(cameras[0].id), 'named clip and camera');
check(deck.selectCamera(null) && deck.selectCamera(cameras[0].name), 'default and named camera selection');
check(deck.seek(.25) && deck.frameSeconds === .25 && deck.seconds === .25, 'exact seconds');
check(deck.sample(3) && deck.frameSeconds === 1, 'nonloop sample clamps at native clip duration');
deck.setLoop(true);
check(deck.sample(1.25) && deck.frameSeconds === .25, 'loop sample uses native seconds');
deck.play(); check(deck.playing, 'native play');
deck.pause(); check(!deck.playing, 'native pause');
deck.setLoop(false);
deck.setPart(accent, {position:[1,null,3], rotation:[0,.5,null], scale:[2,2,2], visible:false});
var controls = deck.getPart('AccentLeft');
check(controls.position.join() === '1,,3' && controls.rotation[1] === .5 &&
      controls.scale.join() === '2,2,2' && controls.visible === false, 'native controls round trip');
check(deck.clearPart(accent) && deck.getPart(accent).scale.every(x => x === null), 'clear restores sampled channels');
for (const value of [[], [1,2], [1,2,3,4], 3, 'bad'])
    throws(() => deck.setPart(accent, {scale:value}), /array|three/);
throws(() => deck.setPart(accent, {scale:[NaN,1,1]}), /finite/);
throws(() => deck.setPart(accent, {visible:1}), /boolean/);
for (const value of [-1, NaN, Infinity]) throws(() => deck.seek(value), /invalid seek|finite/);
throws(() => deck.open('missing.glb'), /open|read|file/);
check(deck.getPart(accent).visible === null, 'failed open preserves valid handles');
check(deck.open('native.glb'), 'reopen');
throws(() => deck.getPart(accent), /stale/);
throws(() => deck.selectClip(clips[0].id), /stale/);
throws(() => deck.selectCamera(cameras[0].id), /stale/);
deck.close(); throws(() => deck.setPart(accent, {}), /closed/);
check(deck.open('duplicate.glb'), 'duplicate-name metadata retains actual Blender channels');
throws(() => deck.getPart('Accent'), /ambiguous.*@.*@/);
check(deck.setPart(deck.parts()[0].id, {visible:false}), 'ID disambiguates');
deck.close();
check(deck.open('typed-names.glb'), 'author names resembling generation handles');
check(deck.parts()[0].name === accent && deck.clips()[0].name === clips[0].id, 'reopened author names exactly match previously emitted stale IDs');
throws(() => deck.getPart(accent), /stale handle/);
throws(() => deck.selectClip(clips[0].id), /stale handle/);
check(deck.getPart(deck.parts()[0].id) && deck.selectClip(deck.clips()[0].id), 'fresh inventory IDs address reserved-shaped names');
deck.close();
check(deck.open('native.glb'), 'restore show');
accent = deck.parts()[0].id;
deck.selectClip(deck.clips()[0].id); deck.selectCamera(deck.cameras()[0].id);
deck.set_blit('SRCALPHA'); check(add_layer(deck), 'normal viewport attachment');
deck.activate();
var frame = 0, times = [0,.9,0,0,0,0];
var controller = new TriggerController();
controller.frame = function () {
    if (frame === 3) deck.setPart(accent, {scale:[0,0,0]});
    if (frame === 4) deck.clearPart(accent);
    check(deck.sample(times[frame++]), 'exact callback sample');
    if (frame === 6) deck.start(); // unload also joins a normal live producer
    return true;
};
check(register_controller(controller), 'normal show callback');
