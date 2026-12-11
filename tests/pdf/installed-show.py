#!/usr/bin/env python3
"""Replay the installed PDF example with checkout access denied in the CLI."""
import argparse
import ctypes
import datetime
import errno
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[2]
UNAVAILABLE_ERRORS = {errno.ENOSYS, errno.EOPNOTSUPP, errno.EPERM, errno.EACCES}


class LandlockUnavailable(OSError):
    pass


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def apply_landlock(allowed, probing=False):
    """Apply v1 read/exec rules; only the controlled capability probe may classify absence."""
    libc = ctypes.CDLL(None, use_errno=True)
    libc.syscall.restype = ctypes.c_long
    def failed(stage):
        code = ctypes.get_errno()
        error = LandlockUnavailable if probing and code in UNAVAILABLE_ERRORS else OSError
        raise error(code, stage + ': ' + os.strerror(code))
    if probing:
        abi = libc.syscall(444, None, 0, 1)  # LANDLOCK_CREATE_RULESET_VERSION
        if abi < 0:
            failed('Landlock ABI query')
        if abi < 1:
            raise RuntimeError('invalid Landlock ABI version')
    class Ruleset(ctypes.Structure):
        _fields_ = [('access', ctypes.c_uint64)]
    class Beneath(ctypes.Structure):
        _pack_ = 1
        _fields_ = [('access', ctypes.c_uint64), ('parent', ctypes.c_int32)]
    access = (1 << 0) | (1 << 2) | (1 << 3)  # execute, read file, read directory
    ruleset = Ruleset(access)
    fd = libc.syscall(444, ctypes.byref(ruleset), ctypes.sizeof(ruleset), 0)
    if fd < 0:
        failed('Landlock create_ruleset')
    try:
        for path in allowed:
            if not path.exists():
                continue
            parent = os.open(path, os.O_PATH | os.O_CLOEXEC)
            try:
                rule = Beneath(access, parent)
                if libc.syscall(445, fd, 1, ctypes.byref(rule), 0) != 0:
                    failed('Landlock add_rule')
            finally:
                os.close(parent)
        if libc.prctl(38, 1, 0, 0, 0) != 0:
            failed('PR_SET_NO_NEW_PRIVS')
        if libc.syscall(446, fd, 0) != 0:
            failed('Landlock restrict_self')
    finally:
        os.close(fd)


def probe_child(root):
    try:
        apply_landlock([root / 'allowed'], probing=True)
        assert (root / 'allowed/visible').read_text() == 'visible', 'allowed probe input unreadable'
        try:
            (root / 'denied').read_bytes()
        except PermissionError:
            pass
        else:
            raise AssertionError('Landlock probe did not deny its excluded input')
    except LandlockUnavailable as error:
        print(json.dumps(dict(status='unavailable', errno=error.errno, diagnostic=str(error))))
        return 77
    except Exception as error:
        print(json.dumps(dict(status='error', diagnostic=str(error))))
        return 1
    print(json.dumps(dict(status='available', allowedRead=True, excludedReadDenied=True)))
    return 0


def probe_landlock():
    # Restriction is irreversible, so probe a short-lived child before installing anything.
    with tempfile.TemporaryDirectory(prefix='pdf-landlock-probe-') as name:
        root = Path(name)
        (root / 'allowed').mkdir()
        (root / 'allowed/visible').write_text('visible')
        (root / 'denied').write_text('excluded')
        output = subprocess.run([sys.executable, str(Path(__file__).resolve()), '--probe-landlock', str(root)],
                                capture_output=True, timeout=5)
        if len(output.stdout) > 4096:
            raise RuntimeError('oversized Landlock capability response')
        result = json.loads(output.stdout)
        if output.returncode == 0 and result.get('status') == 'available':
            assert result.get('allowedRead') and result.get('excludedReadDenied'), result
            return result
        if output.returncode == 77 and result.get('status') == 'unavailable' and result.get('errno') in UNAVAILABLE_ERRORS:
            return result
        raise RuntimeError('Landlock capability/configuration probe failed: ' + str(result))


def restrict_inputs(allowed):
    """Once the facility probe passed, every isolation or input mismatch is a failure."""
    apply_landlock(allowed)
    try:
        source = os.open(REPO / 'tests/pdf/content-slides.pdf', os.O_RDONLY)
    except PermissionError:
        pass
    else:
        os.close(source)
        raise AssertionError('checkout remained readable')


PROBE = r'''
var PDF_SLIDES_SILENT = true;
try {
    include("show.js");
    if (!pdfSlides) throw Error("PDF example unavailable");
    const pages = [], frames = [];
    for (const delta of [0, 1, 1, -1, -1]) {
        if (delta > 0) pdfSlides.next();
        if (delta < 0) pdfSlides.previous();
        const page = pdfSlides.layer.page;
        const frame = pdfSlides.exactFrame(page);
        if (pdfSlides.layer.readyPage !== page) throw Error("wrong exact page");
        const pw = page === 2 ? 180 : page === 1 ? 320 : 400;
        const ph = page === 2 ? 320 : page === 1 ? 180 : 225;
        const scale = Math.min(frame.width/pw, frame.height/ph);
        const w = Math.round(pw*scale), h = Math.round(ph*scale);
        const left = Math.floor((frame.width-w)/2), top = Math.floor((frame.height-h)/2);
        const sample = (x,y) => frame.pixels[(top+Math.floor((1-y)*h))*frame.width+left+Math.floor(x*w)];
        frames.push({page,width:frame.width,height:frame.height,padding:frame.pixels[0],
            samples:[[.15,.8],[.4,.8],[.15,.54],[.4,.54],[.32,.63],[.59375,.7],
                     [.68125,.7],[.76875,.7],[.85625,.7],[31.5/320,39/180],
                     [40/320,39/180],[58/320,39/180],[.83,.2]].map(p=>sample(...p))});
        pages.push(page);
    }
    pdfSlides.previous();
    if (pdfSlides.layer.page !== 1) throw Error("previous page bounds");
    pdfSlides.layer.page = pdfSlides.layer.pageCount;
    pdfSlides.next();
    if (pdfSlides.layer.page !== 3) throw Error("next page bounds");
    pdfSlides.close();
    echo("PDF_INSTALLED_SHOW="+JSON.stringify({pages,frames}));
} catch (error) { echo("PDF_INSTALLED_FAILURE="+String(error)); }
quit();
'''


def verify(prefix, example, enabled, evidence, capability):
    evidence.mkdir(parents=True)
    binary = prefix / 'bin/freej'
    names = ['show.js','capture.js','README.md','content-slides.pdf','LICENSE-fixtures.txt',
             'LICENSE-DejaVu.txt','pdf-builds.md']
    assert all((example/name).is_file() and not (example/name).is_symlink() for name in names)
    assert sha(example/'content-slides.pdf') == 'ab6d9aeccb5baba5e1c4e6cc6df089f8820870c1cc312dba7f0c2cb9fc8595d8'
    (evidence/'home').mkdir()
    (evidence/'fonts.conf').write_text('<fontconfig></fontconfig>\n')
    env = dict(PATH='/no-external-tools',HOME=str(evidence/'home'),LANG='C',
        SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy',FREI0R_PATH='/no-external-modules',
        FONTCONFIG_FILE=str(evidence/'fonts.conf'),FONTCONFIG_PATH=str(evidence))
    env['LD_LIBRARY_PATH']=str(prefix/'lib') + (':' + os.environ['LD_LIBRARY_PATH'] if os.environ.get('LD_LIBRARY_PATH') else '')
    allowed = [prefix,evidence,*(Path(path) for path in env['LD_LIBRARY_PATH'].split(':')),
               *(Path(path) for path in ['/usr','/lib','/lib64','/etc','/dev','/proc'])]
    invocations = []
    def run(label, script):
        command = [str(binary),'-s','640x360','-j',str(script)]
        started = datetime.datetime.now(datetime.timezone.utc).isoformat()
        output = subprocess.run(command,cwd=example,env=env,capture_output=True,timeout=30,
                                preexec_fn=lambda:restrict_inputs(allowed))
        (evidence/(label+'.stdout')).write_bytes(output.stdout)
        (evidence/(label+'.stderr')).write_bytes(output.stderr)
        invocations.append(dict(command=command,cwd=str(example),exit=output.returncode,expectedExit=1,
            startedAt=started,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()))
        assert output.returncode==1,(label,output.returncode,output.stderr[-1024:])
        return output.stdout
    if not enabled:
        output=run('disabled',example/'show.js')
        assert b'PDFLayer unavailable: use a PDF-enabled' in output,output
        detection=evidence/'detect.js'
        detection.write_text('if(typeof PDFLayer!=="undefined")throw Error("PDF constructor leaked");echo("PDF_OFF_CONFIRMED");quit();\n')
        assert b'PDF_OFF_CONFIRMED' in run('capability',detection)
        result=dict(enabled=False,constructorAbsent=True,explanation=True)
    else:
        probe=evidence/'probe.js';probe.write_text(PROBE)
        output=run('replay',probe)
        marker=re.search(rb'PDF_INSTALLED_SHOW=(\{[^\n]+\})',output)
        assert marker,output[-1024:]
        replay=json.loads(marker[1]);assert replay['pages']==[1,2,3,2,1],replay
        expected=[(0xfff01010,8),(0xff10f010,8),(0xff1010f0,8),(0xfff0f010,8),
            (0xffff8000,2),(0xffffffff,2),(0xffbfdfff,2),(0xff7fbfff,2),(0xff0080ff,2),
            (0xff000000,20),(0xffffffff,20),(0xff000000,20)]
        for frame in replay['frames']:
            assert (frame['width'],frame['height'])==(640,360)
            values=expected+[([0xffff0000,0xff00ff00,0xff0000ff][frame['page']-1],0)]
            for actual,(color,tolerance) in zip(frame['samples'],values,strict=True):
                assert actual>>24==255 and all(abs(((actual>>s)&255)-((color>>s)&255))<=tolerance for s in [0,8,16]),(frame['page'],hex(actual),hex(color))
            if frame['page']==2:assert frame['padding']==0
        capture=run('capture',example/'capture.js')
        (evidence/'portrait.ppm').write_bytes(capture)
        tokens=re.sub(rb'#[^\n]*',b'',capture).split()
        assert tokens[:4]==[b'P3',b'640',b'360',b'255'],tokens[:4]
        pixels=list(map(int,tokens[4:]));assert len(pixels)==640*360*3 and all(0<=p<=255 for p in pixels)
        assert pixels[:3]==[0,0,0]
        # Portrait green identity and an embedded JPEG interior in the actual capture.
        left=(640-203)//2
        def ppm(x,y):
            start=(int((1-y)*360)*640+left+int(x*203))*3
            return pixels[start:start+3]
        assert ppm(.83,.2)==[0,255,0]
        assert all(abs(a-b)<=8 for a,b in zip(ppm(.15,.8),[240,16,16]))
        result=dict(enabled=True,pages=replay['pages'],pixelChecks=65,capture=dict(page=2,width=640,height=360,sha256=sha(evidence/'portrait.ppm'),bytes=len(capture)),replay=replay)
    result.update(observedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),binary=dict(path=str(binary),sha256=sha(binary)),
        landlockProbe=capability,subcheckExecuted=True,
        example=dict(path=str(example),files={name:sha(example/name) for name in names}),
        isolation='Landlock read/exec allowlist: installed prefix, evidence, runtime dependency directories, system paths; checkout PDF read denied before every exec',
        allowed=[str(path) for path in allowed],environment=env,invocations=invocations)
    (evidence/'proof.json').write_text(json.dumps(result,indent=2)+'\n')
    print('PASS pdf-installed-show: '+('pages 1,2,3,2,1; 65 content pixel checks; exact portrait PPM capture' if enabled else 'default constructor absent and installed explanation')+'; checkout inaccessible')


def main():
    if len(sys.argv) == 3 and sys.argv[1] == '--probe-landlock':
        return probe_child(Path(sys.argv[2]))
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path)
    parser.add_argument('--prefix',type=Path)
    parser.add_argument('--example',type=Path)
    parser.add_argument('--expect',choices=['on','off'],required=True)
    parser.add_argument('--evidence',type=Path)
    parser.add_argument('--allow-unavailable-isolation', action='store_true',
        help='return CTest skip code 77 only for verified unavailable/disabled/sandbox-denied Landlock')
    args=parser.parse_args()
    capability = probe_landlock()
    if capability['status'] == 'unavailable':
        reason = 'optional checkout isolation unavailable: ' + capability['diagnostic']
        if args.evidence:
            args.evidence.mkdir(parents=True)
            (args.evidence/'proof.json').write_text(json.dumps(dict(status='skipped' if args.allow_unavailable_isolation else 'failed',
                enabled=args.expect=='on',expectedPdf=args.expect,subcheckExecuted=False,landlockProbe=capability,
                reason=reason,observedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()),indent=2)+'\n')
        print(('SKIP' if args.allow_unavailable_isolation else 'FAIL') + ' pdf-installed-show: ' + reason)
        return 77 if args.allow_unavailable_isolation else 1
    with tempfile.TemporaryDirectory(prefix='pdf-installed-show-') as name:
        temporary=Path(name)
        prefix=args.prefix.resolve() if args.prefix else temporary/'prefix'
        if not args.prefix:
            assert args.build,'--build or --prefix is required'
            installed=subprocess.run(['cmake','--install',str(args.build.resolve()),'--prefix',str(prefix)],capture_output=True,timeout=120)
            assert installed.returncode==0,installed.stderr[-2048:]
        example=args.example.resolve() if args.example else prefix/'share/doc/freej/scripts/javascript/examples/pdf-slides'
        verify(prefix,example,args.expect=='on',args.evidence.resolve() if args.evidence else temporary/'evidence',capability)
    return 0


if __name__=='__main__':
    raise SystemExit(main())
