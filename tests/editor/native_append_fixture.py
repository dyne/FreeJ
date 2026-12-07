"""Native append transactions and independent join/playback oracles."""
from array import array
import copy
import fcntl
from fractions import Fraction as F
import json
import os
from pathlib import Path
import subprocess
import time

from test_resolve import document_time as q
from test_probe import run


def screen(cli, project, evidence, *, pause="00:00:01", title="Paused", color=None):
    from test_play import await_title, capture_window, key, owned, playback_environment, x11, xlib
    evidence.mkdir(exist_ok=True)
    pcm = evidence / "device.raw"
    with x11(evidence, os.environ.copy()) as name:
        display = xlib["Display"](name)
        try:
            env = playback_environment(name, pcm)
            command = [cli, "edit", "preview", project, "--screen", "--pause-at", pause, "--timings"]
            with owned(command, evidence, env, "screen") as process:
                window = await_title(display, process, "Sequence "+pause+".000", title, "Paused")
                rgb, w, h = capture_window(display, window, evidence/"assembled.png")
                if color is not None:
                    offset = ((h-40)//2*w+w//2)*3
                    assert rgb[offset:offset+3] == bytes(color)
                key(display, window, ord("q"))
                assert process.wait(timeout=5) == 0
        finally:
            display.x.XCloseDisplay(display.ptr)
    assert any(array("f", pcm.read_bytes()))
    assert "encoder" not in (evidence/"screen.log").read_text().lower()


def exercise(cli, root, env, assets, sounds, passed, build):
    project = root / "native-append.json"
    inverse_file = root / "native-append-undo.json"
    def command(verb, *args):
        return [str(cli), "edit", verb, str(project), *map(str,args), "--json"]
    def call(verb, *args, error=None):
        result = subprocess.run(command(verb,*args),env=env,cwd=root,capture_output=True,timeout=30)
        report = json.loads(result.stdout)
        if error is None:
            assert result.returncode == 0 and report["ok"], (report,result.stderr)
        else:
            assert result.returncode == 2 and report["error"]["code"] == error, report
        return report
    def append(track, source, revision, *args, error=None):
        return call("append", "--track",track,"--input",source,"--expected-revision",revision,*args,error=error)
    def undo(report):
        inverse_file.write_text(json.dumps(report["inverse"]))
        return call("patch","--patch",inverse_file)
    def content(doc): return {k:v for k,v in doc.items() if k!="revision"}
    call("create","--video",assets[0],"--audio",assets[0],"--duration","1/2","--size",16,16)
    base = project.read_bytes()
    original = json.loads(base)
    locks = set(root.glob("*.freej-lock")) | set(root.glob(".*.freej-lock"))
    options = ("--stream",0,"--frames","10:35","--id","shot-2")
    dry = append("video",assets[1],1,*options,"--dry-run")
    assert project.read_bytes() == base and not dry["applied"] and dry["dry_run"]
    assert set(root.glob("*.freej-lock")) | set(root.glob(".*.freej-lock")) == locks
    applied = append("video",assets[1],1,*options)
    assert applied["project"] == dry["project"] and applied["inverse"] == dry["inverse"]
    assert applied["patch"] == dry["patch"] and applied["revision"] == 2
    assert applied["project"]["clips"][-1]["at"] == q(F(1,2))
    assert len(applied["project"]["assets"]) == 2
    before = call("explain","--frame",12)["video"][-1]
    after = call("explain","--frame",13)["video"][-1]
    assert (before["source"]["clip"],before["frame"]["index"]) == ("video-1",12)
    assert (after["source"]["clip"],after["frame"]["index"]) == ("shot-2",10)
    assert after["source_time"] == q(F(21,50))
    saved = project.read_bytes()
    append("video",assets[1],1,*options,error="stale_revision")
    assert project.read_bytes() == saved
    restored = undo(applied)
    assert restored["revision"] == 3 and content(restored["project"]) == content(original)
    passed("native-append-default-rational-end-join-dry-run-stale-retry-and-complete-inverse")

    applied = append("video",assets[1],3,*options)
    before_audio = json.loads(project.read_text())
    sound = append("audio",assets[1],4,"--stream",1,"--start","2/5","--duration",1,"--id","sound-2")
    assert len(sound["project"]["assets"]) == 2 and sound["patch"]["operations"][0]["asset"] is None
    assert sound["project"]["clips"][-1]["asset"] == sound["project"]["clips"][-2]["asset"]
    output = root / "native-assembled.mkv"
    rendered = call("render","-o",output)
    ffmpeg = "ffmpeg"
    pixels = run([ffmpeg,"-v","error","-i",output,"-map","0:v","-pix_fmt","rgb24",
                  "-fps_mode","passthrough","-f","rawvideo","-"]).stdout
    expected = b"".join(bytes((n+10,0,0) if n<13 else (0,0,60+int((F(n,25)-F(1,2)+F(2,5))*25)))*256
                        for n in range(38))
    assert rendered["frames"] == 38 and pixels == expected
    pcm = array("f",run([ffmpeg,"-v","error","-i",output,"-map","0:a","-f","f32le","-"]).stdout)
    expected_pcm = array("f",(v/32768 for pair in sounds[0][:24000]+sounds[1][19200:67200] for v in pair))
    assert pcm == expected_pcm
    screen(cli,project,build/"tests/native-append-evidence",title="shot-2 source 00:00:00.900",color=(0,0,82))
    assert max(array("f",(build/"tests/native-append-evidence/device.raw").read_bytes())) > 0.08
    restored = undo(sound)
    assert restored["revision"] == 6 and content(restored["project"]) == content(before_audio)
    passed("native-append-reuses-AV-asset-independent-RGB-PCM-and-normal-screen-preview")

    # Explicit time is not quantized to cadence; the existing source is reused.
    before_rational = json.loads(project.read_text())
    rational = append("video",assets[0].parent/"."/assets[0].name,6,
                      "--frames","30:35","--at","1001/1000")
    entry = rational["project"]["clips"][-1]
    assert entry["id"] == "clip-1" and entry["at"] == q(F(1001,1000))
    assert entry["range"] == {"unit":"time","start":q(F(6,5)),"end":q(F(7,5))}
    assert len(rational["project"]["assets"]) == 2 and rational["patch"]["operations"][0]["asset"] is None
    assert call("explain","--frame",25)["video"][-1]["source"]["clip"] == "shot-2"
    assert call("explain","--frame",26)["video"][-1]["source"]["clip"] == "clip-1"
    undo(rational)
    assert content(json.loads(project.read_text())) == content(before_rational)
    passed("native-append-explicit-off-grid-time-generated-stable-ID-and-matching-source-reuse")

    offset = root/"append-offset.mov"
    run(["ffmpeg","-v","error","-i",assets[1],"-map","0","-c","copy","-output_ts_offset",5,offset])
    nonzero = append("audio",offset,8,"--stream",1,"--start","1/50","--duration","1/10","--at","1001/1000")
    assert nonzero["project"]["clips"][-1]["range"] == {"unit":"time","start":q(F(251,50)),"end":q(F(128,25))}
    assert len(nonzero["project"]["assets"]) == 3
    undo(nonzero)
    assert content(json.loads(project.read_text())) == content(before_rational)
    passed("native-append-preserves-nonzero-sound-origin-and-removes-introduced-asset-on-undo")

    saved = project.read_bytes()
    for track, options in [("missing",("--duration",1)),("video",("--frames","0:999")),
                           ("audio",("--frames","0:1")),("video",("--duration",1,"--id","sequence")),
                           ("video",("--duration",1,"--stream",1))]:
        append(track,assets[0],10,*options,error="invalid_request")
        assert project.read_bytes() == saved
    broken = copy.deepcopy(applied["inverse"])
    broken["expected_revision"] = 10
    broken["operations"][0]["clip"]["at"] = q(F(99))
    inverse_file.write_text(json.dumps(broken))
    call("patch","--patch",inverse_file,error="invalid_request")
    assert project.read_bytes() == saved
    ambiguous = root/"append-ambiguous.mov"
    run(["ffmpeg","-v","error","-i",assets[0],"-map","0:v","-map","0:a","-map","0:a","-c","copy",ambiguous])
    rejected = append("audio",ambiguous,10,"--duration","1/5",error="invalid_request")
    assert "with --stream" in rejected["error"]["message"]
    explicit = append("audio",ambiguous,10,"--stream",2,"--duration","1/5","--dry-run")
    assert explicit["project"]["clips"][-1]["stream"] == 2 and project.read_bytes() == saved
    passed("native-append-invalid-track-handles-kind-ID-and-tampered-inverse-are-atomic")

    # Both native commands select at the old end before blocking on the shared
    # transaction lock. Only one can publish that expected revision.
    contenders = []
    with (root/".native-append.json.freej-lock").open("r+") as held:
        fcntl.flock(held,fcntl.LOCK_EX)
        try:
            for _ in range(2):
                contenders.append(subprocess.Popen(command("append","--track","video","--input",assets[0],
                    "--duration","1/5","--expected-revision",10),env=env,cwd=root,stdout=subprocess.PIPE,stderr=subprocess.PIPE))
            deadline=time.monotonic()+5
            while not all("locks_lock" in Path(f"/proc/{p.pid}/wchan").read_text() for p in contenders):
                assert all(p.poll() is None for p in contenders) and time.monotonic()<deadline
                time.sleep(.01)
        finally:
            fcntl.flock(held,fcntl.LOCK_UN)
            outcomes=[]
            failures=[]
            for process in contenders:
                try:
                    stdout,stderr=process.communicate(timeout=10)
                    outcomes.append((process.returncode,json.loads(stdout)))
                except BaseException as failure:
                    failures.append(failure)
                finally:
                    if process.poll() is None:
                        process.kill(); process.communicate(timeout=5)
            if failures:
                raise failures[0]
    assert sorted(code for code,_ in outcomes) == [0,2]
    assert next(report for code,report in outcomes if code)["error"]["code"] == "stale_revision"
    assert json.loads(project.read_text())["revision"] == 11
    assert len(json.loads(project.read_text())["clips"]) == len(before_rational["clips"])+1
    passed("native-append-competing-end-selections-serialize-and-recheck-revision")
