#!/usr/bin/env python3
"""Installed cut audition/edit transactions; independent decoded media oracles."""
import copy
import fcntl
from fractions import Fraction as F
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import workspace, document_time as q


def main():
    build = Path(sys.argv[1]).resolve()
    ffmpeg = shutil.which("ffmpeg")
    assert ffmpeg and shutil.which("ffprobe")
    count = 0
    def passed(name):
        nonlocal count
        count += 1
        print("PASS", name)

    with workspace(build) as root:
        package = root / "package"
        run(["cmake", "--install", build, "--prefix", package])
        cli = package / "bin/freej"
        env = os.environ.copy()
        env.update(PATH="/no-runtime-tools", HOME=str(root), SDL_VIDEODRIVER="freej-invalid-driver")
        for key in ["DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE", "PULSE_SERVER"]:
            env.pop(key, None)
        assets = []
        sounds = []
        for incoming in [False, True]:
            name = "b" if incoming else "a"
            rgb = root / (name+".rgb")
            rgb.write_bytes(b"".join(bytes([0,0,n+60] if incoming else [n+10,0,0])*256 for n in range(50)))
            samples = [(n%2000-1000, 1000-n%2000) if not incoming else (3000+n%1000,-3000-n%1000) for n in range(96000)]
            sounds.append(samples)
            pcm = root / (name+".pcm")
            pcm.write_bytes(struct.pack("<192000h", *(v for frame in samples for v in frame)))
            asset = root / (name+".mov")
            run([ffmpeg,"-v","error","-f","rawvideo","-pixel_format","rgb24","-video_size","16x16",
                 "-framerate","25","-i",rgb,"-f","s16le","-ar","48000","-ac","2","-i",pcm,
                 "-map","0:v","-map","1:a","-c:v","rawvideo","-c:a","pcm_s16le","-threads","1",asset])
            assets.append(asset)
        hashes = [hashlib.sha256(a.read_bytes()).hexdigest() for a in assets]
        def clip(name, asset, track, start, end, at=F(0), fade=F(0), audio=False):
            return {"id":name,"asset":asset,"track":track,"stream":1 if audio else 0,"at":q(at),
                    "range":{"unit":"time" if audio else "frames","start":q(start) if audio else start,"end":q(end) if audio else end},
                    "fade_in":q(fade),"fade_out":q(F(0)),"transform":None if audio else {"fit":"fit","rotation":0,"crop":None}}
        original = {"format":"freej-edit","version":2,"id":"sequence","revision":1,
                    "assets":[{"id":"a","path":"a.mov"},{"id":"b","path":"b.mov"}],
                    "tracks":[{"id":"picture","kind":"video"},{"id":"sound","kind":"audio"}],
                    "clips":[clip("out","a","picture",0,30),clip("in","b","picture",10,40,F(1),F(1,5)),
                             clip("out-sound","a","sound",F(1,5),F(33,25),audio=True),
                             clip("lead","b","sound",F(2,5),F(7,5),F(22,25),audio=True)],
                    "canvas":{"width":16,"height":16},"cadence":q(F(25)),"audio":{"sample_rate":48000,"channels":2}}
        project = root / "project.json"
        project.write_text(json.dumps(original))
        patch_file = root / "patch.json"
        def command(verb, *args):
            return [str(cli),"edit",verb,str(project),*map(str,args),"--json"]
        def call(verb, *args, error=None):
            result = subprocess.run(command(verb,*args),env=env,capture_output=True,timeout=30)
            assert result.stdout, (result.returncode,result.stderr)
            answer = json.loads(result.stdout)
            if error is None:
                assert result.returncode == 0 and answer["ok"], (answer,result.stderr)
            else:
                assert result.returncode != 0 and answer["error"]["code"] == error, answer
            return answer
        def patch(operations, expected=None, dry=False, error=None):
            request = {"format":"freej-edit-patch","version":1,
                       "expected_revision":expected if expected is not None else json.loads(project.read_text())["revision"],
                       "operations":operations}
            patch_file.write_text(json.dumps(request))
            return call("patch","--patch",patch_file,*( ["--dry-run"] if dry else []),error=error)
        def inverse(answer):
            patch_file.write_text(json.dumps(answer["inverse"]))
            return call("patch","--patch",patch_file)
        def decode(path, audio=False):
            return run([ffmpeg,"-v","error","-i",path,"-map","0:a" if audio else "0:v",
                        *(["-f","f32le"] if audio else ["-pix_fmt","rgb24","-fps_mode","passthrough","-f","rawvideo"]),"-"]).stdout
        def render(name):
            output = root / (name+".mkv")
            call("render","-o",output)
            return decode(output),decode(output,True)
        from native_design_patch_fixture import design
        design(cli,root,env,original,passed)
        pixels, pcm = render("whole-a")
        expected = []
        for n in range(55):
            if n<25: color = (n+10,0,0)
            elif n<30:
                alpha = F(n-25,5)
                color = (int(F(n+10)*(1-alpha)+F(1,2)),0,int(F(70+n-25)*alpha+F(1,2)))
            else: color = (0,0,70+n-25)
            expected.append(bytes(color)*256)
        assert pixels == b"".join(expected)
        expected_samples = []
        for n in range(105600):
            a = sounds[0][n+9600] if n<53760 else (0,0)
            b = sounds[1][n-42240+19200] if 42240<=n<90240 else (0,0)
            expected_samples.extend((a[c]+b[c])/32768 for c in range(2))
        assert pcm == struct.pack("<211200f",*expected_samples)
        passed("whole-project-independent-dissolve-and-J-cut-oracle")

        def preview(name):
            directory = root / name
            report = call("preview","--around","in","--context-frames",4,"-o",directory)
            assert json.loads((directory/"preview.json").read_text()) == report
            return directory,report
        def verify_preview(directory, report, video, audio, cadence=F(25)):
            r = report["media"]
            assert decode(directory/"preview.mkv") == video[r["first_frame"]*768:r["end_frame"]*768]
            assert decode(directory/"preview.mkv",True) == audio[r["first_sample"]*8:r["end_sample"]*8]
            sheet = (directory/"contact-sheet.html").read_text()
            for frame in report["frames"]:
                n = frame["frame"]
                assert decode(directory/frame["file"]) == video[n*768:(n+1)*768]
                assert f"Frame {n} at " in sheet and frame["file"] in sheet
                assert frame["time"] == q(F(n)/cadence)
        directory, report = preview("audition-a")
        assert report["media"]["first_frame"] == 18 and report["media"]["end_frame"] == 33
        assert {(b["clip"],b["edge"]) for b in report["boundaries"]} == {("in","start"),("lead","start"),("out-sound","end")}
        verify_preview(directory,report,pixels,pcm)
        passed("paired-BMP-contact-sheet-and-A/V-preview-match-whole-across-dissolve")

        move = [{"op":"move","clip":"in","at":q(F(27,25))}]
        before = project.read_bytes()
        dry = patch(move,dry=True)
        assert project.read_bytes() == before and not dry["applied"]
        assert dry["affected"][0]["first_frame"] == 25 and dry["affected"][0]["end_frame"] == 57
        changed = patch(move)
        assert changed["project"] == dry["project"] and changed["affected"] == dry["affected"]
        moved_pixels, moved_pcm = render("whole-b")
        changed_frames = [n for n in range(57) if pixels[n*768:(n+1)*768] != moved_pixels[n*768:(n+1)*768]]
        assert changed_frames and all(25<=n<57 for n in changed_frames)
        assert moved_pcm[:len(pcm)] == pcm and moved_pcm[len(pcm):] == bytes(3840*8)
        directory_b, report_b = preview("audition-b")
        verify_preview(directory_b,report_b,moved_pixels,moved_pcm)
        assert report_b["revision"] == 2 and report["revision"] == 1
        passed("two-frame-cut-move-dry-run-predicts-changed-output-and-B-preview")
        saved = project.read_bytes()
        patch(move,expected=1,error="stale_revision")
        assert project.read_bytes() == saved
        inverse(changed)
        restored = json.loads(project.read_text())
        assert {k:v for k,v in restored.items() if k!="revision"} == {k:v for k,v in original.items() if k!="revision"}
        assert render("whole-restored") == (pixels,pcm)
        passed("retry-is-stale-without-double-apply-and-inverse-restores-media")

        trimmed = patch([{"op":"trim","clip":"in","range":{"unit":"frames","start":10,"end":35}}])
        assert trimmed["resolved"]["output_frame_count"] == 50
        inverse(trimmed)
        split = patch([{"op":"split","clip":"in","time":q(F(7,5)),"new_clip":"in-right"}])
        assert call("explain","--frame",35)["video"][-1]["source"]["clip"] == "in-right"
        assert render("whole-split") == (pixels,pcm)
        saved = project.read_bytes()
        tampered = copy.deepcopy(split["inverse"])
        tampered["operations"][0]["original"]["asset"] = "a"
        patch_file.write_text(json.dumps(tampered))
        call("patch","--patch",patch_file,error="invalid_request")
        assert project.read_bytes() == saved
        inverse(split)
        assert render("whole-joined") == (pixels,pcm)
        passed("stable-ID-trim-and-split-inverses-preserve-exact-timeline")

        audio_move = patch([{"op":"move","clip":"lead","at":q(F(9,10))}])
        audio_pixels, moved_audio = render("audio-moved")
        assert audio_pixels == pixels
        affected = audio_move["affected"][0]
        changed_samples = [n for n in range(105600) if pcm[n*8:(n+1)*8] != moved_audio[n*8:(n+1)*8]]
        assert changed_samples and all(affected["first_sample"]<=n<affected["end_sample"] for n in changed_samples)
        inverse(audio_move)
        audio_split = patch([{"op":"split","clip":"lead","time":q(F(7,5)),"new_clip":"lead-right"}])
        assert render("audio-split") == (pixels,pcm)
        inverse(audio_split)
        audio_trim = patch([{"op":"trim","clip":"lead","range":{"unit":"time","start":q(F(2,5)),"end":q(F(13,10))}}])
        audio_pixels, trimmed_audio = render("audio-trimmed")
        assert audio_pixels == pixels
        assert trimmed_audio[:85440*8] == pcm[:85440*8]
        assert trimmed_audio[85440*8:] == bytes((105600-85440)*8)
        inverse(audio_trim)
        assert render("audio-restored") == (pixels,pcm)
        passed("audio-move-trim-split-predictions-and-inverses-match-independent-samples")

        normal = project.read_bytes()
        delayed = json.loads(normal)
        delayed["tracks"][1]["mix"] = {"delay":q(F(1,5))}
        project.write_text(json.dumps(delayed))
        try:
            delayed_video, delayed_pcm = render("delayed-whole")
            assert delayed_video == pixels
            independent_pcm = bytes(9600*8)+struct.pack("<192000f",*expected_samples[:192000])
            assert delayed_pcm == independent_pcm
            for edge,boundary in (("--around",27),("--around-end",52)):
                bundle = root / ("delayed-start" if edge=="--around" else "delayed-end")
                report = call("preview",edge,"lead","--context-frames",1,"-o",bundle)
                assert report["media"]["first_frame"] == boundary-1
                assert report["media"]["end_frame"] == boundary+2
                selected = report["boundaries"][0]
                assert selected["time"] == q(F(boundary,25))
                verify_preview(bundle,report,delayed_video,independent_pcm)
            passed("delayed-audio-start-and-end-previews-use-audible-boundaries")

            def affected_audio(answer, before_pcm, after_pcm, begin, end):
                r = answer["affected"][0]
                assert r["begin"] == q(begin) and r["end"] == q(end), r
                assert r["first_frame"] == int(begin*25) and r["end_frame"] == -(-end*25//1), r
                assert r["first_sample"] == int(begin*48000) and r["end_sample"] == int(end*48000), r
                changed = [n for n in range(105600) if before_pcm[n*8:(n+1)*8] != after_pcm[n*8:(n+1)*8]]
                assert changed and all(r["first_sample"]<=n<r["end_sample"] for n in changed)

            moved = patch([{"op":"move","clip":"lead","at":q(F(9,10))}])
            moved_video, moved_pcm = render("delayed-moved")
            assert moved_video == delayed_video
            assert next(c for c in moved["project"]["clips"] if c["id"]=="lead")["at"] == q(F(9,10))
            affected_audio(moved,independent_pcm,moved_pcm,F(27,25),F(21,10))
            undone = inverse(moved)
            assert render("delayed-move-undone") == (delayed_video,independent_pcm)
            affected_audio(undone,moved_pcm,independent_pcm,F(27,25),F(21,10))

            trimmed = patch([{"op":"trim","clip":"lead","range":{"unit":"time","start":q(F(2,5)),"end":q(F(13,10))}}])
            trimmed_video, trimmed_pcm = render("delayed-trimmed")
            assert trimmed_video == delayed_video
            affected_audio(trimmed,independent_pcm,trimmed_pcm,F(27,25),F(52,25))
            undone = inverse(trimmed)
            assert render("delayed-trim-undone") == (delayed_video,independent_pcm)
            affected_audio(undone,trimmed_pcm,independent_pcm,F(27,25),F(52,25))
            passed("delayed-audio-move-trim-and-undo-ranges-cover-decoded-sample-changes")
        finally:
            project.write_bytes(normal)

        before = project.read_bytes()
        patch(move + [{"op":"trim","clip":"out","range":{"unit":"frames","start":0,"end":999}}],error="invalid_request")
        assert project.read_bytes() == before
        patch([{"op":"split","clip":"in","time":q(F(7,5)),"new_clip":"out"}],error="invalid_request")
        assert project.read_bytes() == before
        passed("multi-operation-invalid-range-and-ID-collision-are-atomic")

        saved = project.read_bytes()
        patch(move,dry=True)
        proposal = call('preview','--around','in','--proposal',patch_file,'-o',root/'candidate-file')
        assert project.read_bytes()==saved and proposal['proposal']['applied'] is False
        applied = patch(move)
        applied_bytes = project.read_bytes()
        call('preview','--around','in','--proposal',patch_file,'-o',root/'stale-file',error='stale_revision')
        assert project.read_bytes()==applied_bytes and not (root/'stale-file').exists()
        call('preview','--around','in','-o',root/'applied-file')
        for audio in [False,True]:
            assert decode(root/'candidate-file/preview.mkv',audio)==decode(root/'applied-file/preview.mkv',audio)
        inverse(applied)
        passed('file-proposal-retains-grammar-and-matches-applied-picture-mix-with-stale-byte-atomicity')

        # Hold the exact CLI lock; verify both contenders reach the blocked lock.
        revision = json.loads(project.read_text())["revision"]
        contenders = []
        lock_path = root / ".project.json.freej-lock"
        with lock_path.open("r+") as held:
            fcntl.flock(held,fcntl.LOCK_EX)
            try:
                for n,at in enumerate([F(26,25),F(27,25)]):
                    request = {"format":"freej-edit-patch","version":1,"expected_revision":revision,
                               "operations":[{"op":"move","clip":"in","at":q(at)}]}
                    path = root / f"writer-{n}.json"
                    path.write_text(json.dumps(request))
                    contenders.append(subprocess.Popen(command("patch","--patch",path),env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE))
                deadline = time.monotonic()+5
                while True:
                    assert all(p.poll() is None for p in contenders), "contender escaped held project lock"
                    if all("locks_lock" in Path(f"/proc/{p.pid}/wchan").read_text() for p in contenders):
                        break
                    assert time.monotonic()<deadline, "contenders did not both reach the injected lock"
                    time.sleep(.01)
            finally:
                fcntl.flock(held,fcntl.LOCK_UN)
                outcomes = []
                for p in contenders:
                    try:
                        out,err = p.communicate(timeout=10)
                    except subprocess.TimeoutExpired:
                        p.kill();p.communicate();raise
                    outcomes.append((p.returncode,json.loads(out)))
        assert sorted(status for status,_ in outcomes) == [0,2]
        assert [answer["error"]["code"] for status,answer in outcomes if status] == ["stale_revision"]
        winner = next(answer for status,answer in outcomes if status==0)
        assert json.loads(project.read_text()) == winner["project"]
        assert json.loads(project.read_text())["revision"] == revision+1
        inverse(winner)
        assert render("whole-after-writers") == (pixels,pcm)
        passed("two-gated-writers-one-publication-one-stale-all-processes-settled")

        normal = project.read_bytes()
        fractional = json.loads(normal)
        fractional["cadence"] = q(F(30000,1001))
        project.write_text(json.dumps(fractional))
        try:
            fractional_video, fractional_audio = render("fractional-whole")
            fractional_dir, fractional_report = preview("fractional-preview")
            verify_preview(fractional_dir,fractional_report,fractional_video,fractional_audio,F(30000,1001))
            r = fractional_report["media"]
            assert r["first_sample"] == -(-r["first_frame"]*1001*48000//30000)
        finally:
            project.write_bytes(normal)
        passed("30000-over-1001-range-preview-preserves-absolute-sample-phase")

        sentinel = (directory/"preview.json").read_bytes()
        call("preview","--around","in","-o",directory,error="invalid_request")
        assert (directory/"preview.json").read_bytes() == sentinel
        normal = project.read_bytes()
        bad = json.loads(normal)
        bad["clips"].append(clip("tiny","a","picture",0,1,F(11,5)))
        bad["clips"][-1]["range"] = {"unit":"time","start":q(F(0)),"end":q(F(1,10000))}
        project.write_text(json.dumps(bad))
        try:
            call("preview","--around","tiny","-o",root/"failed-preview",error="unavailable_capability")
            assert not (root/"failed-preview").exists()
        finally:
            project.write_bytes(normal)
        assert not list(root.glob(".*.freej-preview-*")) and not list(root.glob(".*.freej-edit-*"))
        assert [hashlib.sha256(a.read_bytes()).hexdigest() for a in assets] == hashes
        passed("failed-preview-cleans-staging-preserves-prior-bundle-and-assets")

        source = root / "captions.srt"
        srt = ("1\r\n00:00:00,040 --> 00:00:00,080\r\n...\r\n\r\n"
               "2\r\n00:00:00,080 --> 00:00:00,120\r\n...\r\n\r\n"
               "3\r\n00:00:00,120 --> 00:00:00,160\r\nfunctions. Please give a\r\n\r\n"
               "4\r\n00:00:00,160 --> 00:00:00,200\r\nfunctions. Please give a\r\n\r\n"
               "5\r\n00:00:00,200 --> 00:00:00,240\r\n...\r\n").encode()
        source.write_bytes(srt)
        digest = hashlib.sha256(srt).hexdigest()
        attachment = {"id":"captions","asset":"a","stream":0,"path":source.name,
                      "sha256":digest,"source_time_base":q(F(1,1000))}
        sequence = json.loads(normal)
        sequence["subtitle_attachments"] = [attachment]
        sequence["clips"].append(clip("again","a","picture",1,5,F(2)))
        project.write_text(json.dumps(sequence))
        revision = sequence["revision"]
        before = project.read_bytes()

        def caption(n, text=None, hidden=False):
            return {"op":"set_caption","attachment":"captions","sha256":digest,
                    "cue":f"srt-{n}","text":text,"hidden":hidden}

        def occurrence(frame):
            item, = call("explain","--frame",frame)["subtitles"]
            return item

        replacement = "Été à Zürich…"
        ops = [caption(1,hidden=True),caption(3,hidden=True),caption(2,replacement)]
        predicted = patch(ops,dry=True)
        assert project.read_bytes() == before and not predicted["applied"]
        applied = patch(ops)
        assert applied["project"] == predicted["project"] == json.loads(project.read_text())
        assert applied["affected"][0]["before"] == {"text":"...","hidden":False}
        assert applied["affected"][0]["after"] == {"text":"...","hidden":True}
        for frame,text in [(1,"..."),(3,"functions. Please give a"),
                           (50,"..."),(52,"functions. Please give a")]:
            entry = occurrence(frame)
            assert entry["cue"]["text"] == text and entry["caption"] == {"text":text,"hidden":True}
        for frame in [2,51]:
            entry = occurrence(frame)
            assert entry["cue"]["text"] == "..." and entry["caption"] == {"text":replacement,"hidden":False}
        for frame,text in [(4,"functions. Please give a"),(5,"...")]:
            entry = occurrence(frame)
            assert entry["cue"]["text"] == text and "caption" not in entry
        validated = call("validate")["resolved"]["subtitle_attachments"][0]
        assert [cue["text"] for cue in validated["cues"]] == ["...","...","functions. Please give a","functions. Please give a","..."]
        assert validated["caption_overrides"]["srt-2"] == {"text":replacement,"hidden":False}
        assert validated["sha256"] == digest
        edited = project.read_bytes()
        patch([caption(4,hidden=True)],expected=revision,error="stale_revision")
        patch([caption(4,hidden=True),caption(999,hidden=True)],error="invalid_request")
        assert project.read_bytes() == edited
        assert source.read_bytes() == srt
        passed("caption-patch-uses-cue-ID-across-occurrences-and-preserves-original-text")

        inverse(applied)
        assert "caption_overrides" not in json.loads(project.read_text())["subtitle_attachments"][0]
        assert all("caption" not in occurrence(n) for n in range(1,6))
        patch(ops)
        restored = patch([caption(1),caption(2)])
        assert "caption" not in occurrence(1) and "caption" not in occurrence(2)
        inverse(restored)
        assert occurrence(1)["caption"]["hidden"] and occurrence(2)["caption"]["text"] == replacement
        passed("caption-restore-and-generated-inverse-preserve-source-cues")

        edited = project.read_bytes()
        remapped = srt.replace(b"1\r\n",b"999\r\n",1).replace(b"2\r\n00",b"1\r\n00",1)
        source.write_bytes(remapped)
        call("validate",error="subtitle_digest_mismatch")
        project_with_reimport = json.loads(edited)
        project_with_reimport["subtitle_attachments"][0]["sha256"] = hashlib.sha256(remapped).hexdigest()
        project.write_text(json.dumps(project_with_reimport))
        message = call("validate",error="subtitle_digest_mismatch")["error"]
        assert message["field"].endswith("/caption_overrides/srt-1/sha256")
        del project_with_reimport["subtitle_attachments"][0]["caption_overrides"]
        project.write_text(json.dumps(project_with_reimport))
        remapped_project = project.read_bytes()
        rejected = patch([caption(1,hidden=True)],error="subtitle_digest_mismatch")["error"]
        assert rejected["field"] == "/patch/operations/0/sha256"
        assert occurrence(2)["cue"]["id"] == "srt-1" and "caption" not in occurrence(2)
        assert project.read_bytes() == remapped_project and source.read_bytes() == remapped
        passed("caption-edits-reject-reimport-with-reassigned-cue-number")

        terms = root / "terms.srt"
        term_bytes = (b"1\n00:00:00,040 --> 00:00:00,080\nECBSA.\n\n"
                      b"2\n00:00:00,080 --> 00:00:00,120\nECBSA.\n\n"
                      b"3\n00:00:00,120 --> 00:00:00,160\nShrink the diagram.\n")
        terms.write_bytes(term_bytes)
        term_digest = hashlib.sha256(term_bytes).hexdigest()
        project_with_reimport["subtitle_attachments"] = [dict(attachment,path=terms.name,sha256=term_digest)]
        project_with_reimport["caption_glossary"] = [
            {"replacement":"ECDSA","variants":["ECBSA"]}, {"replacement":"SHRINCS","variants":["shrink","shrinks"]},
        ]
        project.write_text(json.dumps(project_with_reimport))
        patch([dict(caption(2,hidden=True),sha256=term_digest)])
        before = project.read_bytes()
        report = call("suggest-captions","--attachment","captions")
        choice = {entry["cue"]["id"]:entry["operation"] for entry in report["suggestions"]}
        assert set(choice) == {"srt-1","srt-2","srt-3"}
        assert project.read_bytes() == before and terms.read_bytes() == term_bytes
        selected = [choice["srt-1"],choice["srt-2"]]
        revision = report["expected_revision"]
        dry = patch(selected,expected=revision,dry=True)
        assert project.read_bytes() == before and dry["dry_run"] and not dry["applied"]
        applied = patch(selected,expected=revision)
        assert applied["project"] == dry["project"]
        assert occurrence(1)["caption"] == {"text":"ECDSA.","hidden":False}
        assert occurrence(2)["caption"] == {"text":"ECDSA.","hidden":True}
        assert occurrence(3)["cue"]["text"] == "Shrink the diagram." and "caption" not in occurrence(3)
        saved = project.read_bytes()
        remaining, = call("suggest-captions","--attachment","captions")["suggestions"]
        assert remaining["operation"] == choice["srt-3"]
        patch(selected,expected=revision,error="stale_revision")
        assert project.read_bytes() == saved and terms.read_bytes() == term_bytes
        inverse(applied)
        assert "caption" not in occurrence(1) and occurrence(2)["caption"] == {"text":"ECBSA.","hidden":True}
        passed("caption-glossary-selection-preserves-declined-and-hidden-cues-and-is-idempotent")
        from native_append_fixture import exercise
        exercise(cli,root,env,assets,sounds,passed,build)
    print(f"PASS edit-audition: {count} cases")


if __name__ == "__main__":
    main()
