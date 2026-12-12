"""Exercise the installed Blender/movie/file-beat example with source reads denied."""
import argparse
import datetime
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('pdf_isolation', REPO/'tests/pdf/installed-show.py')
isolation = importlib.util.module_from_spec(spec)
spec.loader.exec_module(isolation)

PROBE = r'''
var BLENDER_SHOW_SILENT = true;
try {
    include('show.js');
    if (!blenderShow) throw Error('enabled installed example absent');
    let rest;
    for (let attempt=0;attempt<50 && !rest;++attempt) {
        run(0);
        try { rest=blenderShow.snapshot(0); } catch(error) {
            if (!/published frame/.test(String(error))) throw error;
        }
    }
    if (!rest) throw Error('movie source never published');
    let state, beat;
    for (let frame=1;frame<100;++frame) {
        state=blenderShow.advance(frame/25); run(0);
        if (state.scale>1) { beat=blenderShow.snapshot(frame/25);break; }
    }
    if (!beat || !beat.state.beatCount) throw Error('decoded file cue never emitted a beat');
    function alpha(frame) { return frame.pixels.reduce((n,p)=>n+((p>>>24)>0?1:0),0); }
    function verify(sample) {
        if (sample.frame.width!==128 || sample.frame.height!==96) throw Error('installed geometry');
        let visible=0, clear=0;
        for(let i=0;i<sample.frame.pixels.length;++i) {
            const s=sample.scene.pixels[i]>>>0,b=sample.video.pixels[i]>>>0,p=sample.frame.pixels[i]>>>0;
            const a=s>>>24;
            if(a) ++visible; else ++clear;
            for(const shift of [0,8,16]) {
                const expected=Math.round((((s>>>shift)&255)*a+((b>>>shift)&255)*(255-a))/255);
                if(Math.abs(((p>>>shift)&255)-expected)>2) throw Error('installed composite mismatch '+i+
                    ' scene='+s.toString(16)+' video='+b.toString(16)+' composed='+p.toString(16));
            }
        }
        if (!visible || !clear) throw Error('scene or transparent moving background missing');
        return {visible,clear,pixels:sample.frame.pixels.length,scale:sample.state.scale,
            beatCount:sample.state.beatCount,seconds:sample.state.seconds,published:sample.state.published};
    }
    const resting=verify(rest), pulsing=verify(beat);
    const changedVideo=rest.video.pixels.reduce((n,p,i)=>n+(p!==beat.video.pixels[i]?1:0),0);
    if(!changedVideo) throw Error('installed footage did not move');
    blenderShow.scene.clearPart(blenderShow.accent);blenderShow.scene.sample(beat.state.seconds);
    const cleared=picture_sample(blenderShow.scene,beat.state.seconds);
    if(alpha(beat.scene)<=alpha(cleared)) throw Error('file beat did not enlarge rendered part');
    blenderShow.close();
    echo('BLENDER_INSTALLED='+JSON.stringify({resting,pulsing,changedVideo,pulsePixels:alpha(beat.scene),clearedPixels:alpha(cleared)}));
} catch(error) { echo('BLENDER_INSTALLED_FAILURE='+String(error)); }
quit();
'''

def sha(path): return hashlib.sha256(path.read_bytes()).hexdigest()

def verify(prefix, enabled, evidence, capability, static=False, package=False):
    evidence.mkdir(parents=True)
    docs = prefix/'share/doc/freej'
    example = (prefix/'examples/javascript' if package else docs/'scripts/javascript/examples')/'blender-playback'
    names=['show.js','README.md','scene.glb','moving.mkv','clicks.wav','LICENSE-media.txt','blender-export.md','blender-javascript.md']
    assert all((example/n).is_file() and not (example/n).is_symlink() for n in names)
    assert sha(example/'scene.glb')=='4db197bcdfc31a278d972207955a356ec4d990d5ab2280eb16880673dff0af0e'
    if not package:
        metadata=(prefix/'lib/pkgconfig/freej.pc').read_text()
        static = 'profile=static' in metadata.splitlines()
        capabilities=next(line.split('=',1)[1].split() for line in metadata.splitlines() if line.startswith('capabilities='))
        assert ('blender' in capabilities)==enabled,'installed capability metadata disagrees'
    if enabled:
        notices = prefix/'licenses' if package else docs
        assert (notices/'threepp/threepp-LICENSE').is_file() and (notices/'threepp/NOTICE').is_file()
        if static:
            assert (notices/'ray/LICENSE.md').is_file() and (notices/'ray/NOTICE').is_file()
        assert not list(prefix.rglob('*.glsl')), 'runtime shaders must not be loose files'
    env=dict(PATH='/no-external-tools',HOME=str(evidence),LANG='C',SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',
        FREI0R_PATH='/no-external-modules')
    allowed = [prefix, evidence, Path('/dev'), Path('/proc')]
    if not static:
        env.update(LIBGL_ALWAYS_SOFTWARE='1', EGL_PLATFORM='surfaceless', MESA_SHADER_CACHE_DISABLE='true')
        env['LD_LIBRARY_PATH']=str(prefix/'lib')+(':'+os.environ['LD_LIBRARY_PATH'] if os.environ.get('LD_LIBRARY_PATH') else '')
        allowed.extend(Path(p) for p in env['LD_LIBRARY_PATH'].split(':'))
        allowed.extend(Path(p) for p in ['/usr','/lib','/lib64','/etc'])
    invocations=[]
    def run(label,script,missing_context=False):
        path=evidence/(label+'.js');path.write_text(script)
        runenv=env.copy()
        if missing_context:runenv['__EGL_VENDOR_LIBRARY_FILENAMES']='/freej-missing-egl-vendor.json'
        command=[str(prefix/'bin/freej'),'-s','128x96','-j',str(path)]
        started=datetime.datetime.now(datetime.timezone.utc).isoformat()
        result=subprocess.run(command,cwd=example,env=runenv,capture_output=True,timeout=30,
            preexec_fn=lambda:isolation.restrict_inputs(allowed))
        for stream in ['stdout','stderr']:(evidence/(label+'.'+stream)).write_bytes(getattr(result,stream))
        invocations.append(dict(command=command,cwd=str(example),environment=runenv,exit=result.returncode,expectedExit=1,
            startedAt=started,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()))
        assert result.returncode==1,(label,result.returncode,result.stderr[-2048:])
        return result.stdout
    if enabled:
        output=run('replay',PROBE)
        marker=re.search(rb'BLENDER_INSTALLED=(\{[^\n]+\})',output)
        assert marker,output[-2048:]
        replay=json.loads(marker[1]);assert replay['resting']['scale']==1 and replay['pulsing']['scale']==1.4
        outcome=dict(enabled=True, replay=replay)
        if not static:
            output=run('no-context',"try { new BlenderLayer(128,96).open('scene.glb'); } catch(error) { if(!/EGL/.test(String(error))) throw error;echo('BLENDER_EGL_ERROR_CONFIRMED'); } quit();",True)
            assert b'BLENDER_EGL_ERROR_CONFIRMED' in output,output[-2048:]
            outcome['missingContextScriptVisible'] = True
    else:
        output=run('disabled',"include('show.js');")
        assert b'BlenderLayer unavailable: build FreeJ on Linux' in output,output[-2048:]
        output=run('capability',"if(typeof BlenderLayer!=='undefined') throw Error('OFF constructor leaked');echo('BLENDER_OFF_CONFIRMED');quit();")
        assert b'BLENDER_OFF_CONFIRMED' in output
        outcome=dict(enabled=False,constructorAbsent=True,explanation=True)
    outcome.update(observedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),subcheckExecuted=True,
        landlockProbe=capability,isolation='Landlock installed-prefix/dependencies/system allowlist; checkout PDF read denied before every exec',
        binary=dict(path=str(prefix/'bin/freej'),sha256=sha(prefix/'bin/freej')),files={n:sha(example/n) for n in names},
        environment=env,allowed=[str(p) for p in allowed],invocations=invocations)
    (evidence/'proof.json').write_text(json.dumps(outcome,indent=2)+'\n')
    print('PASS blender-installed-show (' + ('static Ray' if static and enabled else 'EGL' if enabled else 'disabled') + ')')

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path);parser.add_argument('--prefix',type=Path)
    parser.add_argument('--expect',choices=['on','off'],required=True);parser.add_argument('--evidence',type=Path)
    parser.add_argument('--allow-unavailable-isolation',action='store_true')
    parser.add_argument('--static-package',action='store_true')
    args=parser.parse_args();capability=isolation.probe_landlock()
    if capability['status']!='available':
        outcome=dict(status='skipped' if args.allow_unavailable_isolation else 'failed',subcheckExecuted=False,
            landlockProbe=capability,observedAt=datetime.datetime.now(datetime.timezone.utc).isoformat())
        if args.evidence:
            args.evidence.mkdir(parents=True);(args.evidence/'proof.json').write_text(json.dumps(outcome,indent=2)+'\n')
        print(('SKIP' if args.allow_unavailable_isolation else 'FAIL')+' blender-installed-show: '+capability['diagnostic'])
        return 77 if args.allow_unavailable_isolation else 1
    with tempfile.TemporaryDirectory(prefix='blender-installed-show-') as name:
        temporary=Path(name);prefix=args.prefix.resolve() if args.prefix else temporary/'prefix'
        if not args.prefix:
            assert args.build,'--build or --prefix is required'
            installed=subprocess.run(['cmake','--install',str(args.build.resolve()),'--prefix',str(prefix)],capture_output=True,timeout=120)
            assert installed.returncode==0,installed.stderr[-2048:]
        verify(prefix,args.expect=='on',args.evidence.resolve() if args.evidence else temporary/'evidence',capability, static=args.static_package, package=args.static_package)
    return 0

if __name__=='__main__':raise SystemExit(main())
