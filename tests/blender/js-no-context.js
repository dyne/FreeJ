var scene = new BlenderLayer(64, 48), caught = false;
try { scene.open('native.glb'); }
catch (error) {
    if (!/EGL/.test(String(error))) throw error;
    caught = true;
}
if (!caught) throw Error('missing EGL context did not reach script');
scene.close();
