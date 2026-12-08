#!/usr/bin/env python3
"""Exercise independent verifier ceilings with real render/decode and RSS evidence."""
import copy
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from test_resolve import workspace, document_time


def q(n):
    return document_time(Fraction(n))


def main():
    build = Path(sys.argv[1]).resolve()
    profile = sys.argv[2]
    ffmpeg, ffprobe = shutil.which("ffmpeg"), shutil.which("ffprobe")
    assert ffmpeg and ffprobe
    evidence = build / "tests/edit-verify-long-evidence"
    evidence.mkdir(exist_ok=True)
    result = {"profile": profile, "host": {"machine": os.uname().machine,
              "meminfo": Path("/proc/meminfo").read_text(),
              "free_storage_bytes": shutil.disk_usage(build).free}, "cases": [], "skipped": []}
    with workspace(build) as root:
        package = root / "package"
        subprocess.run(["cmake", "--install", build, "--prefix", package], check=True,
                       stdout=subprocess.DEVNULL)
        cli = package / "bin/freej"
        env = dict(os.environ, PATH="/no-runtime-tools", HOME=str(root), SDL_VIDEODRIVER="freej-invalid-driver")
        env["LD_LIBRARY_PATH"] = str(package / "lib") + ":" + env.get("LD_LIBRARY_PATH", "")
        oracle_env = os.environ.copy()
        oracle_env.pop("LD_LIBRARY_PATH",None)

        def ff(*args):
            subprocess.run([ffmpeg,"-nostdin","-hide_banner","-v","error","-y",*map(str,args)],
                           check=True, timeout=240, stdout=subprocess.DEVNULL, env=oracle_env)

        def call(name, *args, bad=None):
            command = [str(cli),"edit",*map(str,args),"--json"]
            started = time.strftime("%Y-%m-%dT%H:%M:%SZ",time.gmtime())
            start = time.monotonic()
            stdout, stderr = evidence / f"{name}.json", evidence / f"{name}.stderr"
            # wait4 reports this child's maximum RSS, not an earlier child's high water mark.
            with stdout.open("wb") as out, stderr.open("wb") as err:
                process = subprocess.Popen(command,env=env,cwd=root,stdout=out,stderr=err)
                _, status, usage = os.wait4(process.pid,0)
                process.returncode = os.waitstatus_to_exitcode(status)
            report = json.loads(stdout.read_text())
            record = {"name":name,"command":command,"cwd":str(root),"observedAt":started,
                      "exit":process.returncode,"seconds":time.monotonic()-start,
                      "peak_rss_kib":usage.ru_maxrss,"report_sha256":hashlib.sha256(stdout.read_bytes()).hexdigest()}
            result["cases"].append(record)
            if bad:
                assert process.returncode == 2 and any(i["field"] == bad for i in report.get("issues",[])), report
            else:
                assert process.returncode == 0 and report["ok"], (report,stderr.read_text())
            return report, record

        def source(name, size, fps, seconds, rate=48000, channels=1, audio=True):
            movie = root / f"{name}-source.mkv"
            rgb = root / f"{name}.rgb"
            width,height = map(int,size.split("x"))
            rgb.write_bytes(bytes((40,72,96))*width*height)
            inputs = ["-stream_loop","-1","-f","rawvideo","-pixel_format","rgb24",
                      "-video_size",size,"-framerate",fps,"-i",rgb]
            if audio:
                # Compressed constant PCM supplies cheap repeatable long input.
                pcm = root / f"{name}.s16"
                with pcm.open("wb") as f: f.truncate(int(Fraction(seconds)*rate)*channels*2)
                inputs += ["-f","s16le","-ar",rate,"-ac",channels,"-i",pcm]
            ff(*inputs,"-t",float(seconds),"-c:v","ffv1","-pix_fmt","bgr0","-threads","1",
               *(["-c:a","flac"] if audio else []),movie)
            rgb.unlink()
            if audio: pcm.unlink()
            return movie

        def project(name, movie, width, height, fps, seconds, rate=48000, channels=1, audio=True, title=False):
            def clip(id, stream, track):
                return {"id":id,"asset":"source","stream":stream,"track":track,"at":q(0),
                        "range":{"unit":"time","start":q(0),"end":q(seconds)},
                        "fade_in":q(0),"fade_out":q(0),
                        "transform":None if stream else {"fit":"fit","rotation":0,"crop":None}}
            doc = {"format":"freej-edit","version":2,"revision":1,"id":name,
                   "assets":[{"id":"source","path":movie.name}],
                   "tracks":[{"id":"picture","kind":"video"}],"clips":[clip("slide",0,"picture")],
                   "canvas":{"width":width,"height":height},"cadence":q(fps),
                   "audio":{"sample_rate":rate,"channels":channels}}
            if audio:
                doc["tracks"].append({"id":"speech","kind":"audio"})
                doc["clips"].append(clip("speech-clip",1,"speech"))
            if title:
                font = root / "DejaVuSans.ttf"
                if not font.exists(): shutil.copyfile(Path(__file__).parent / "fonts/DejaVuSans.ttf",font)
                doc["titles"] = [{"id":"heading","text":"Keynote","begin":q(0),"end":q(seconds),
                    "font":{"path":font.name,"sha256":hashlib.sha256(font.read_bytes()).hexdigest()},
                    "size":12,"wrap_width":90,"align":"left","padding":0,"foreground":"#ffffffff",
                    "background":"#00000000","outline":{"width":0,"color":"#00000000"},
                    "safe":dict.fromkeys(("left","right","top","bottom"),0),
                    "transform":{"x":2,"y":2,"scale":q(1),"rotation":0}}]
            path = root / f"{name}.json"
            path.write_text(json.dumps(doc))
            shutil.copyfile(path,evidence/path.name)
            return path

        def render_verify(name, project, frames, samples=None):
            output = root / f"{name}.mkv"
            call(f"{name}-render","render",project,"-o",output)
            report, record = call(f"{name}-verify","verify",project,output,"--target","technical")
            assert report["video"]["decoded_frames"] == frames, report
            if samples is not None: assert report["audio"]["decoded_samples"] == samples, report
            record.update(bytes=output.stat().st_size,artifact_sha256=report["artifact"]["sha256"],
                          decoded_frames=frames,decoded_samples=samples,duration=report["expected_duration"])
            print(f"PASS {name}: {frames} frames, {samples} samples, {record['bytes']} bytes, {record['peak_rss_kib']} KiB",flush=True)
            return output, report, record

        keynote = source("keynote","96x64",1,301)
        rss = []
        for seconds in (2,20,301):
            path = project(f"keynote-{seconds}",keynote,96,64,1,seconds,title=True)
            output, report, measured = render_verify(f"keynote-{seconds}",path,seconds,seconds*48000)
            assert report["av_sync"]["content"] is None # intentional steady silence, no invented cue
            rss.append(measured["peak_rss_kib"])
            if seconds < 301: output.unlink()
        assert max(rss)-min(rss) < 32*1024, rss
        assert max(rss) < 128*1024, rss
        # Late picture content failure on the long output, independent of clock checks.
        corrupt = root / "keynote-late.mkv"
        ff("-i",output,"-map","0","-map_metadata","0","-vf",
           "drawbox=c=black:t=fill:enable='gte(t,300)'","-c:v","ffv1","-threads","1","-c:a","copy",corrupt)
        bad, _ = call("keynote-late-rejected","verify",path,corrupt,"--target","technical",bad="/video/pixels")
        assert next(i for i in bad["issues"] if i["field"]=="/video/pixels")["at"] == q(300)
        output.unlink(); corrupt.unlink(); keynote.unlink()

        frames_source = source("frames","16x16",240,76,audio=False)
        path = project("frames",frames_source,16,16,240,76,audio=False)
        output, _, _ = render_verify("frames",path,18240)
        output.unlink(); frames_source.unlink()

        raster_source = source("4k","3840x2160",25,Fraction(3,25),audio=False)
        path = project("4k",raster_source,3840,2160,25,Fraction(3,25),audio=False)
        output, report, measured = render_verify("4k",path,3)
        assert report["view"]["width"] == 3840 and report["view"]["height"] == 2160
        assert measured["peak_rss_kib"] < 1024*1024, measured
        output.unlink(); raster_source.unlink()

        free = shutil.disk_usage(root).free
        if os.environ.get("FREEJ_VERIFY_LARGE_FILE") != "1" or free < 4*1024**3:
            why = "set FREEJ_VERIFY_LARGE_FILE=1" if os.environ.get("FREEJ_VERIFY_LARGE_FILE") != "1" else "requires 4 GiB free scratch storage"
            result["skipped"].append({"name":"over-2gib","reason":why,"free_storage_bytes":free})
            print("SKIP over-2gib:",why,flush=True)
        else:
            large_source = source("large","16x16",1,351,192000,8)
            path = project("large",large_source,16,16,1,351,192000,8)
            output, report, measured = render_verify("large",path,351,351*192000)
            assert output.stat().st_size > 2*1024**3
            assert measured["peak_rss_kib"] < 256*1024, measured
            # Locate a real PCM packet beyond 2 GiB. Modify it in place after
            # the valid pass, retaining packet/clock metadata and avoiding a
            # second multi-gigabyte payload. Nonzero finite floats differ from
            # the intentional zero source at every possible byte alignment.
            packets = json.loads(subprocess.check_output([ffprobe,"-v","error",
                "-select_streams","a:0","-show_packets","-show_entries","packet=pos,size,pts_time","-of","json",output],env=oracle_env))["packets"]
            packet = next(p for p in reversed(packets) if int(p["pos"])>2*1024**3 and int(p["size"])>128)
            offset = int(packet["pos"])+int(packet["size"])-64
            with output.open("r+b") as f:
                f.seek(offset); original = f.read(16)
                assert original == bytes(16), original
                f.seek(offset); f.write(bytes([0x3e])*16)
            rejected, negative = call("large-late-rejected","verify",path,output,"--target","technical",bad="/audio/pcm")
            first = next(i for i in rejected["issues"] if i["field"]=="/audio/pcm")["at"]
            assert Fraction(first["num"],first["den"]) >= 350, first
            negative.update(mutated_offset=offset,packet=packet,first_failure=first,bytes=output.stat().st_size)
            output.unlink(); large_source.unlink()
        result["fixture_bytes_deleted"] = True
    (evidence/"summary.json").write_text(json.dumps(result,indent=2)+"\n")
    print(f"{5 + (not result['skipped'])} deliveries verified; {len(result['skipped'])} large-file cases skipped",flush=True)


if __name__ == "__main__":
    main()
