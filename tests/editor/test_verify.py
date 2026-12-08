#!/usr/bin/env python3
"""Verify an installed delivery with independent decode and meter controls."""
from fractions import Fraction
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
from test_probe import run
from test_resolve import document_time, workspace


WIDTH, HEIGHT, RATE, FPS = 96, 64, 48000, 25
FRAME_COUNT = 50
CUE_FRAME = 20
CLICK = CUE_FRAME * RATE // FPS
COLORS = ((16, 16, 16), (229, 229, 229), (181, 59, 51), (64, 175, 101))


def main():
    build = Path(sys.argv[1]).resolve()
    evidence = build / "tests/edit-verify-evidence"
    evidence.mkdir(exist_ok=True)
    ffmpeg, ffprobe = shutil.which("ffmpeg"), shutil.which("ffprobe")
    assert ffmpeg and ffprobe, "verification needs the independent FFmpeg tools"
    with workspace(build) as root:
        package = root / "package"
        run(["cmake", "--install", build, "--prefix", package])
        env = os.environ.copy()
        env.update(PATH="/no-runtime-tools", HOME=str(root / "home"), SDL_VIDEODRIVER="freej-invalid-driver")
        for key in ["DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE", "PULSE_SERVER"]:
            env.pop(key, None)
        env["LD_LIBRARY_PATH"] = str(package / "lib") + ":" + env.get("LD_LIBRARY_PATH", "")
        Path(env["HOME"]).mkdir()
        cli = package / "bin/freej"
        from layout_identity import check_layout_identity
        check_layout_identity(cli,root/'layout-identity')
        from delivery_snapshot import check_delivery_snapshot
        check_delivery_snapshot(cli,build/'tests/editor-delivery-snapshot-driver',root/'delivery-snapshot')
        count = 0

        def passes(name, details=""):
            nonlocal count
            count += 1
            print(f"PASS {name} {details}".rstrip(), flush=True)

        def call(*args, field=None):
            proc = subprocess.run([cli, "edit", *map(str, args), "--json"],
                                  cwd=root, env=env, capture_output=True, timeout=60)
            answer = json.loads(proc.stdout)
            if field:
                assert proc.returncode == 2 and not answer["ok"], (answer, proc.stderr)
                fields = [i["field"] for i in answer.get("issues", [])]
                if "error" in answer:
                    fields.append(answer["error"]["field"])
                assert field in fields, (field, answer, proc.stderr)
            else:
                assert proc.returncode == 0 and answer["ok"], (args, answer, proc.stderr)
            return answer

        def ff(*args, verbose=False):
            return run([ffmpeg, "-nostdin", "-hide_banner", "-v", "info" if verbose else "error",
                        "-y", *map(str, args)])

        def probe(path):
            return json.loads(run([ffprobe, "-v", "error", "-show_streams", "-show_format",
                                   "-of", "json", path]).stdout)

        def decode_rgb(path, vp9=False):
            codec = ["-c:v", "libvpx-vp9"] if vp9 else []
            return ff(*codec, "-i", path, "-map", "0:v:0", "-pix_fmt", "rgb24",
                      "-threads", "1", "-f", "rawvideo", "-").stdout

        def decode_pcm(path, opus=False):
            codec = ["-c:a", "libopus"] if opus else []
            return ff(*codec, "-i", path, "-map", "0:a:0", "-f", "f32le", "-").stdout

        def loudness(path):
            log = ff("-i", path, "-vn", "-af", "ebur128=peak=true", "-f", "null", "-",
                     verbose=True).stderr.decode()
            return (float(re.findall(r"^\s*I:\s*([\-\d.]+) LUFS", log, re.M)[-1]),
                    float(re.findall(r"^\s*Peak:\s*([\-\d.]+) dBFS", log, re.M)[-1]))

        def retain(name, report, *files):
            (evidence / f"{name}.json").write_text(json.dumps(report, indent=2) + "\n")
            for path in files:
                shutil.copyfile(path, evidence / path.name)

        rgb_bar = b"".join(bytes(color) * (WIDTH//4) for color in COLORS) * HEIGHT
        rgb_flash = bytes([245, 245, 245]) * WIDTH * HEIGHT
        pictures = [rgb_flash if i == CUE_FRAME else rgb_bar for i in range(FRAME_COUNT)]
        exact_rgb = b"".join(pictures)
        (root / "bars.rgb").write_bytes(exact_rgb)
        amplitude = 10 ** ((-16 + 3.01) / 20)
        samples = [amplitude * math.sin(2 * math.pi * 997 * i / RATE) for i in range(FRAME_COUNT * RATE // FPS)]
        for i in range(384):
            samples[CLICK + i] = 0.73 * math.sin(math.pi * i / 384) * math.cos(2 * math.pi * 1700 * i / RATE)
        pcm_bytes = struct.pack(f"<{len(samples)}f", *samples)
        (root / "sound.f32").write_bytes(pcm_bytes)
        source = root / "source.mov"
        ff("-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", f"{WIDTH}x{HEIGHT}", "-framerate", FPS,
           "-i", root / "bars.rgb", "-f", "f32le", "-ar", RATE, "-ac", 1, "-i", root / "sound.f32",
           "-c:v", "rawvideo", "-threads", 1, "-c:a", "pcm_f32le", source)
        project = root / "edit.json"
        doc = json.loads((package / "share/doc/freej/editor/editor-example.json").read_text())
        doc["canvas"] = {"width": WIDTH, "height": HEIGHT}
        doc["assets"][0]["path"] = source.name
        doc["clips"][0].update(audio_stream=1, range={"unit": "frames", "start": 0, "end": FRAME_COUNT})
        project.write_text(json.dumps(doc))
        effect_home = Path(env["HOME"]) / ".freej/plugins"
        if sys.argv[2] == "compatibility":
            cache = dict(line.split("=", 1) for line in (build / "CMakeCache.txt").read_text().splitlines()
                         if "=" in line and not line.startswith(("#","//")))
            sdk = Path(cache["pkgcfg_lib_SDL_SDL3:FILEPATH"]).parents[3]
            effect_home.mkdir(parents=True)
            shutil.copyfile(sdk / "effects/modules/brightness.so", effect_home / "brightness.so")
        installed = call("capabilities")
        capabilities = installed["delivery"]
        assert capabilities["reference"]["available"], capabilities
        reference = root / "reference.mkv"
        call("render", project, "-o", reference)
        verified = call("verify", project, reference)
        assert decode_rgb(reference) == exact_rgb and decode_pcm(reference) == pcm_bytes
        assert verified["video"]["first"]["rgb24_sha256"] == hashlib.sha256(rgb_bar).hexdigest()
        assert verified["video"]["last"]["rgb24_sha256"] == hashlib.sha256(rgb_bar).hexdigest()
        assert verified["audio"]["decoded_samples"] == len(samples), verified
        assert verified["audio"]["leading_discard_samples"] == verified["audio"]["trailing_discard_samples"] == 0
        retain("verified-reference", verified, reference, source, project)
        passes("reference-exact", f"{len(exact_rgb)} RGB bytes / {len(pcm_bytes)} PCM bytes")
        unavailable_env = dict(env, TMPDIR=str(root / "absent-scratch-directory"))
        unavailable = subprocess.run([cli,"edit","verify",project,reference,"--json"],
                                     env=unavailable_env,capture_output=True,timeout=60)
        unavailable_report = json.loads(unavailable.stdout)
        assert unavailable.returncode == 2 and unavailable_report["error"]["field"] == "/verification/storage", unavailable_report
        passes("scratch-storage-unavailable-diagnostic")
        # Source clocks retain the trim origin; encoded clocks start at zero.
        # The independent raw fixture contains one flash/click inside the trim.
        offset_project = root / "offset.json"
        offset_doc = copy.deepcopy(doc)
        offset_first, offset_end = 10, 45
        offset_doc["clips"][0]["range"] = {"unit":"frames","start":offset_first,"end":offset_end}
        offset_project.write_text(json.dumps(offset_doc))
        offset_reference = root / "offset.mkv"
        call("render", offset_project, "-o", offset_reference)
        offset_result = call("verify", offset_project, offset_reference)
        frame_bytes = WIDTH * HEIGHT * 3
        offset_pcm = pcm_bytes[offset_first*RATE//FPS*4:offset_end*RATE//FPS*4]
        assert decode_rgb(offset_reference) == exact_rgb[offset_first*frame_bytes:offset_end*frame_bytes]
        assert decode_pcm(offset_reference) == offset_pcm
        assert offset_result["video"]["first"]["begin"] == document_time(Fraction(0))
        assert offset_result["video"]["end_time"] == document_time(Fraction(offset_end-offset_first,FPS))
        retain("verified-offset-reference", offset_result, offset_reference, offset_project)
        passes("nonzero-source-trim-reference-clock-and-exact-media")
        # A nonfinite sample outside the selected source trim never enters
        # composition. Streaming must preserve the original range contract.
        outside_pcm = root / "outside-trim.f32"
        outside_pcm.write_bytes(struct.pack("<f",float("nan"))+pcm_bytes[4:])
        outside_source = root / "outside-trim.mov"
        ff("-i",source,"-f","f32le","-ar",RATE,"-ac",1,"-i",outside_pcm,
           "-map","0:v","-map","1:a","-c:v","copy","-c:a","pcm_f32le",outside_source)
        outside_doc = copy.deepcopy(offset_doc)
        outside_doc["assets"][0]["path"] = outside_source.name
        outside_project = root / "outside-trim.json"
        outside_project.write_text(json.dumps(outside_doc))
        outside_output = root / "outside-trim.mkv"
        call("render",outside_project,"-o",outside_output)
        outside_report = call("verify",outside_project,outside_output)
        assert outside_report["audio"]["decoded_samples"] == len(offset_pcm)//4
        passes("source-trim-excludes-unselected-nonfinite-pcm")
        calibrated = root / "intersample.mov"
        quarter_rate = [0.98*math.cos(math.pi/4+math.pi*i/2) for i in range(len(samples))]
        tone = root / "intersample.f32"
        tone.write_bytes(struct.pack(f"<{len(quarter_rate)}f", *quarter_rate))
        ff("-i", source, "-f", "f32le", "-ar", RATE, "-ac", 1, "-i", tone,
           "-map", "0:v", "-map", "1:a", "-c:v", "copy", "-c:a", "pcm_f32le", calibrated)
        tone_project = root / "intersample.json"
        tone_doc = copy.deepcopy(doc)
        tone_doc["assets"][0]["path"] = calibrated.name
        tone_project.write_text(json.dumps(tone_doc))
        tone_output = root / "tone.mkv"
        call("render", tone_project, "-o", tone_output)
        tone_report = call("verify", tone_project, tone_output)
        tone_meter = tone_report["audio"]["meter"]
        assert tone_report["av_sync"]["content"] is None, tone_report["av_sync"]
        _, independent_peak = loudness(tone_output)
        assert abs(independent_peak-tone_meter["true_peak_dbtp"]) <= 0.35, (independent_peak,tone_meter)
        assert tone_meter["true_peak_dbtp"]-tone_meter["sample_peak_dbfs"] > 2.5, tone_meter
        retain("intersample-calibration", {"freej":tone_meter,"reference_dbtp":independent_peak})
        passes("intersample-calibration", f"sample {tone_meter['sample_peak_dbfs']:.3f} dBFS / FreeJ {tone_meter['true_peak_dbtp']:.3f} dBTP / independent {independent_peak:.2f} dBTP")

        font = root / "font.ttf"
        shutil.copyfile(Path(__file__).parent / "fonts/DejaVuSans.ttf", font)
        font_digest = hashlib.sha256(font.read_bytes()).hexdigest()
        effect = next(e for e in installed["effects"] if e["display_name"].lower()=="brightness")

        def q(n):
            return document_time(Fraction(n))

        def clip(id, track, stream):
            return {"id":id,"asset":"asset","track":track,"stream":stream,"at":q(Fraction(1,5)),
                    "range":{"unit":"time","start":q(0),"end":q(2)},"fade_in":q(0),"fade_out":q(0),
                    "transform":None if stream else {"fit":"fit","rotation":0,"crop":None}}

        title = {"id":"title","text":"FreeJ","begin":q(1),"end":q(Fraction(6,5)),
                 "font":{"path":font.name,"sha256":font_digest},"size":12,"wrap_width":80,"align":"left",
                 "padding":0,"foreground":"#ffffffff","background":"#00000000","outline":{"width":0,"color":"#00000000"},
                 "safe":{"left":0,"right":0,"top":0,"bottom":0},"transform":{"x":2,"y":2,"scale":q(1),"rotation":0}}
        sequence = {"format":"freej-edit","version":2,"id":"sequence","revision":1,
                    "assets":[{"id":"asset","path":source.name}],
                    "tracks":[{"id":"video","kind":"video"},{"id":"audio","kind":"audio"}],
                    "clips":[clip("picture","video",0),clip("sound","audio",1)],
                    "canvas":{"width":WIDTH,"height":HEIGHT},"cadence":q(FPS),"audio":{"sample_rate":RATE,"channels":2},
                    "titles":[title],"effects":[{"id":"effect","plugin":effect["id"],"bypass":True,"parameters":{}}]}
        sequence_project = root / "sequence.json"
        sequence_project.write_text(json.dumps(sequence))
        with_identity = root / "identity.mkv"
        call("render", sequence_project, "-o", with_identity)
        sequence_result = call("verify", sequence_project, with_identity)
        assert sequence_result["identity"]["fonts"] == [{"title":"title","sha256":font_digest}]
        assert sequence_result["identity"]["effects"][0]["build_sha256"] == effect["build_sha256"]
        assert sequence_result["identity"]["sources"]["asset"] == hashlib.sha256(source.read_bytes()).hexdigest()
        assert sequence_result["video"]["black"]["intentional_frames"] == sequence_result["silence"]["intentional_frames"] == 5
        assert not sequence_result["video"]["black"]["unexpected_frames"] and not sequence_result["silence"]["unexpected_frames"]
        retain("verified-sequence-reference", sequence_result)
        passes("font-effect-source-identity-and-intentional-gap")
        # Cross decoder/mixer blocks and the 256-record analysis cache. The
        # long middle gap is authored black/silence, and the final picture is
        # partial. Faults after that gap must retain their first actual time.
        window_doc = copy.deepcopy(sequence)
        window_doc.pop("titles")
        window_doc.pop("effects")
        for original in list(window_doc["clips"]):
            later = copy.deepcopy(original)
            later["id"] += "-later"
            later["at"] = q(5)
            later["range"]["end"] = q(Fraction(1913,1000))
            window_doc["clips"].append(later)
        window_project = root / "windows.json"
        window_project.write_text(json.dumps(window_doc))

        def check_windows(preset):
            lossy = preset == "webm-sdr"
            suffix = "webm" if lossy else "mkv"
            output = root / f"windows.{suffix}"
            call("render", window_project, "--preset", preset, "-o", output)
            good = call("verify", window_project, output, "--target", "technical")
            assert good["expected_duration"] == q(Fraction(6913,1000))
            assert good["video"]["decoded_frames"] == 173
            assert good["audio"]["decoded_samples"] == 331824
            assert good["video"]["black"]["intentional_frames"] == 75
            assert not good["silence"]["unexpected_frames"]
            retain(f"verified-windows-{preset}", good)
            bad = root / f"windows-corrupt.{suffix}"
            ff("-copyts", "-i", output, "-map", "0", "-map_metadata", "0",
               "-vf", "drawbox=x=0:y=0:w=iw:h=ih:c=black:t=fill:enable='between(t,5.12,5.20)'",
               "-af", "volume=0:enable='between(t,5.12,5.24)'",
               "-c:v", "libvpx-vp9" if lossy else "ffv1",
               "-c:a", "libopus" if lossy else "pcm_f32le",
               *(["-color_range","tv","-colorspace","bt709","-color_primaries","bt709","-color_trc","bt709"] if lossy else []),
               "-avoid_negative_ts", "disabled", bad)
            rejected = call("verify", window_project, bad, "--target", "technical", field="/video/black")
            assert rejected["video"]["black"]["first_unexpected"] == q(Fraction(128,25)), rejected
            audio_fault = next(issue for issue in rejected["issues"] if issue["field"] == "/audio/silence")
            at = Fraction(audio_fault["at"]["num"],audio_fault["at"]["den"])
            assert Fraction(128,25) <= at <= Fraction(132,25), rejected
            if not lossy:
                assert next(i for i in rejected["issues"] if i["field"] == "/video/pixels")["at"] == q(Fraction(128,25))
                assert next(i for i in rejected["issues"] if i["field"] == "/audio/pcm")["at"] == q(Fraction(128,25))
            retain(f"rejected-windows-{preset}", rejected)
            passes(f"bounded-windows-{preset}-late-corruption-partial-tail-intentional-black-silence")

        check_windows("reference")
        if sys.argv[2] == "static":
            assert not capabilities["webm-sdr"]["available"], capabilities
            sentinel = root / "no.webm"
            sentinel.write_bytes(b"previous")
            for command in [("validate", root / "missing.json"), ("render", root / "missing.json", "-o", sentinel)]:
                result = call(*command, "--preset", "webm-sdr", field="/preset")
                assert result["error"]["code"] == "unavailable_capability", result
            assert sentinel.read_bytes() == b"previous"
            passes("static-unavailable-before-project-and-publication")
            print(f"{count} executed, 0 failed, 0 skipped")
            return

        assert capabilities["webm-sdr"]["available"], capabilities
        check_windows("webm-sdr")
        offset_webm = root / "offset.webm"
        call("render", offset_project, "--preset", "webm-sdr", "-o", offset_webm)
        offset_result = call("verify", offset_project, offset_webm)
        offset_rgb = decode_rgb(offset_webm, vp9=True)
        offset_floats = [value for value, in struct.iter_unpack("<f", decode_pcm(offset_webm, opus=True))]
        offset_count = offset_end-offset_first
        assert len(offset_rgb) == offset_count*frame_bytes and len(offset_floats)*4 == len(offset_pcm)
        offset_flash = max(range(offset_count), key=lambda i: sum(offset_rgb[i*frame_bytes:(i+1)*frame_bytes]))
        offset_click = max(range(len(offset_floats)), key=lambda i: abs(offset_floats[i]))
        assert offset_flash == CUE_FRAME-offset_first
        assert 0 <= 1000*(offset_click/RATE-offset_flash/FPS) <= 10
        cue = offset_result["video"]["content"]["cue"]
        assert cue["expected_frame"] == cue["delivered_frame"] == offset_flash
        assert cue["expected_at"] == cue["delivered_at"] == q(Fraction(offset_flash,FPS))
        assert cue["lag"] == q(0) and offset_result["av_sync"]["audio_minus_picture_content_lag"] == q(0)
        retain("verified-offset-webm", offset_result, offset_webm)
        passes("nonzero-source-trim-webm-independent-flash-click-and-cue-clock")
        webm = root / "delivery.webm"
        call("validate", project, "--preset", "webm-sdr")
        call("render", project, "--preset", "webm-sdr", "-o", webm)
        verified = call("verify", project, webm)
        independent = probe(webm)["streams"]
        assert [x["codec_name"] for x in independent] == ["vp9", "opus"], independent
        video = independent[0]
        assert tuple(video[k] for k in ("pix_fmt","color_range","color_space","color_primaries","color_transfer")) == (
            "yuv420p","tv","bt709","bt709","bt709"), video
        assert verified["artifact"]["sha256"] == hashlib.sha256(webm.read_bytes()).hexdigest()
        assert verified["video"]["decoded_frames"] == FRAME_COUNT and verified["audio"]["decoded_samples"] == len(samples)
        assert verified["audio"]["leading_discard_samples"] == 312
        start_delta = verified["av_sync"]["start_delta"]
        assert abs(Fraction(start_delta["num"], start_delta["den"])) <= Fraction(1,1000), verified
        rgb = decode_rgb(webm, vp9=True)
        floats = list(value for value, in struct.iter_unpack("<f", decode_pcm(webm, opus=True)))
        assert len(rgb) == len(exact_rgb) and len(floats) == len(samples)
        pixels = WIDTH * HEIGHT * 3
        delta = max(abs(rgb[(i*pixels+(HEIGHT//2*WIDTH+x)*3+c)] - color[c])
                    for i in (0,49) for x,color in zip((12,36,60,84),COLORS) for c in range(3))
        assert delta <= 8, delta
        flash = max(range(FRAME_COUNT),key=lambda i: sum(rgb[i*pixels:(i+1)*pixels]))
        click = max(range(len(floats)), key=lambda i: abs(floats[i]))
        sync_ms = 1000*(click/RATE-flash/FPS)
        assert flash == CUE_FRAME and 0 <= sync_ms <= 10, (flash, click, sync_ms)
        assert verified["av_sync"]["content"]["audio_lag_ms"] == 0, verified["av_sync"]
        passes("webm-independent-rgb-pcm-sync", f"max center-bar error {delta} RGB levels, flash {flash}, click {click}, delta {sync_ms:.3f} ms")

        lufs, peak = loudness(webm)
        meter = verified["audio"]["meter"]
        assert abs(lufs-meter["integrated_lufs"]) <= 0.2 and abs(peak-meter["true_peak_dbtp"]) <= 0.35, (lufs, peak, meter)
        assert abs(lufs+16) <= 0.5 and -5 <= peak <= -1.5, (lufs, peak)
        retain("verified-webm", verified, webm)
        retain("webm-independent", {"streams":independent,"bar_error_levels":delta,"flash_frame":flash,
             "click_sample":click,"sync_ms":sync_ms,"integrated_lufs":lufs,"true_peak_dbtp":peak})
        passes("independent-loudness-true-peak", f"reference {lufs:.2f} LUFS / {peak:.2f} dBTP; FreeJ {meter['integrated_lufs']:.3f} / {meter['true_peak_dbtp']:.3f}")

        # A partial picture interval and non-Opus-block length both survive mux
        # rounding and decoder discard. The independent stream omits padding.
        trimmed = root / "trim.json"
        trim_doc = copy.deepcopy(doc)
        trim_end = Fraction(1913,1000)
        trim_doc["clips"][0]["range"] = {"unit":"time","start":q(0),"end":q(trim_end)}
        trimmed.write_text(json.dumps(trim_doc))
        partial = root / "partial.webm"
        call("render", trimmed, "--preset", "webm-sdr", "-o", partial)
        partial_result = call("verify", trimmed, partial)
        sample_count = int(trim_end*RATE)
        assert partial_result["expected_duration"] == q(trim_end) and partial_result["video"]["end_time"] == q(trim_end)
        assert partial_result["audio"]["decoded_samples"] == sample_count == len(decode_pcm(partial, opus=True))//4
        discarded = partial_result["audio"]["trailing_discard_samples"]
        assert 0 < discarded < 960, partial_result
        retain("verified-partial", partial_result)
        passes("partial-picture-and-opus-tail", f"{sample_count} audible samples, 312 leading and {discarded} trailing discarded")

        # BT.601-derived color bars supply a different matrix from delivery.
        # Read only tile centers to exclude chroma downsampling at hard edges.
        for color_range in ("tv","pc"):
            yuv = root / f"{color_range}.mkv"
            ff("-i", source, "-map", "0:v", "-vf", f"scale=out_color_matrix=bt601:out_range={color_range},setsar=4/3",
               "-c:v", "ffv1", "-pix_fmt", "yuv420p", "-color_range", color_range,
               "-colorspace", "smpte170m", "-color_primaries", "bt470bg", "-color_trc", "smpte170m", yuv)
            rotated = root / f"{color_range}.mp4"
            # A standard MP4 display matrix is independent of the container
            # used for the YUV conversion above.
            signaled = "limited" if color_range == "tv" else "full"
            ff("-noautorotate", "-display_rotation:v:0", 90, "-i", yuv, "-map", "0:v",
               "-vf", f"setparams=range={signaled}:color_primaries=bt470bg:color_trc=smpte170m:colorspace=smpte170m",
               "-c:v", "libx264", "-qp", 0, "-preset", "ultrafast", "-pix_fmt", "yuv420p",
               "-color_range", color_range, "-colorspace", "smpte170m", "-color_primaries", "bt470bg",
               "-color_trc", "smpte170m", "-movflags", "+write_colr", rotated)
            source_tags = probe(rotated)["streams"][0]
            assert (source_tags["color_range"],source_tags["color_space"],source_tags["sample_aspect_ratio"]) == (
                color_range,"smpte170m","4:3"), source_tags
            assert source_tags["side_data_list"][0]["rotation"] == 90, source_tags
            geom_doc = copy.deepcopy(doc)
            geom_doc["assets"][0]["path"] = rotated.name
            geom_doc["clips"][0]["audio_stream"] = None
            geom_doc["clips"][0]["range"]["end"] = 8
            geom_project = root / f"{color_range}.json"
            geom_project.write_text(json.dumps(geom_doc))
            display = root / f"display-{color_range}.webm"
            call("render", geom_project, "--preset", "webm-sdr", "-o", display)
            outgoing = probe(display)["streams"][0]
            assert (outgoing["width"],outgoing["height"],outgoing["sample_aspect_ratio"]) == (HEIGHT,WIDTH,"3:4"), outgoing
            assert (outgoing["color_range"],outgoing["color_space"],outgoing["color_primaries"],
                    outgoing["color_transfer"]) == ("tv","bt709","bt470bg","smpte170m"), outgoing
            color_bytes = decode_rgb(display, vp9=True)
            maximum = max(abs(color_bytes[((WIDTH-1-x)*HEIGHT+HEIGHT//2)*3+c] - color[c])
                          for x,color in zip((12,36,60,84),COLORS) for c in range(3))
            assert maximum <= 8, (color_range, maximum)
            steady_picture = call("verify", geom_project, display)["video"]["content"]
            assert steady_picture["cue"] is None, steady_picture
            passes(f"convert-{color_range}-bt601-and-rotate-with-sar", f"max center-bar error {maximum} RGB levels")

        hdr = root / "hdr.mp4"
        ff("-i", source, "-map", "0:v", "-vf",
           "format=yuv420p,setparams=range=limited:color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc",
           "-c:v", "libx264", "-pix_fmt", "yuv420p",
           "-color_range", "tv", "-colorspace", "bt2020nc", "-color_primaries", "bt2020",
           "-color_trc", "smpte2084", "-movflags", "+write_colr", hdr)
        assert probe(hdr)["streams"][0]["color_transfer"] == "smpte2084"
        hdr_doc = copy.deepcopy(doc)
        hdr_doc["assets"][0]["path"] = hdr.name
        hdr_doc["clips"][0]["audio_stream"] = None
        hdr_project = root / "hdr.json"
        hdr_project.write_text(json.dumps(hdr_doc))
        hdr_result = call("validate", hdr_project, "--preset", "webm-sdr", field="/assets/0/path")
        assert hdr_result["error"]["code"] == "unavailable_capability" and "HDR" in hdr_result["error"]["message"]
        passes("hdr-explicitly-rejected-at-validation")

        with_gap = root / "gapped.webm"
        call("render", sequence_project, "--preset", "webm-sdr", "-o", with_gap)
        gaps = call("verify", sequence_project, with_gap, "--target", "technical")
        assert gaps["audio"]["stream"]["channels"] == 2 and gaps["audio"]["decoded_samples"] == RATE*22//10
        assert gaps["video"]["black"]["intentional_frames"] == 5 and gaps["silence"]["intentional_frames"] >= 4
        retain("verified-stereo-with-gaps", gaps)
        bad_gap = root / "dropout.webm"
        ff("-copyts", "-i", with_gap, "-map", "0",
           "-vf", "drawbox=x=0:y=0:w=iw:h=ih:c=black:t=fill:enable='between(t,0.5,0.68)'",
           "-af", "volume=0:enable='between(t,0.46,0.72)'", "-c:v", "libvpx-vp9", "-c:a", "libopus",
           "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv",
           "-avoid_negative_ts", "disabled", bad_gap)
        dropped = call("verify", sequence_project, bad_gap, "--target", "technical", field="/video/black")
        assert dropped["video"]["black"]["intentional_frames"] == 5
        assert dropped["video"]["black"]["unexpected_frames"] > 0 and dropped["silence"]["unexpected_frames"] > 0, dropped
        assert any(issue["field"] == "/audio/silence" for issue in dropped["issues"])
        retain("rejected-dropout", dropped)
        passes("reject-unexpected-black-and-silence")

        shifted = root / "shifted.webm"
        ff("-copyts", "-i", webm, "-map", "0", "-c:v", "copy", "-af", "adelay=40,atrim=duration=2",
           "-c:a", "libopus", "-avoid_negative_ts", "disabled", shifted)
        shift_report = call("verify", project, shifted, field="/audio/sync")
        assert shift_report["audio"]["decoded_samples"] == len(samples)
        assert shift_report["av_sync"]["content"]["audio_lag_ms"] == 40, shift_report["av_sync"]
        retain("rejected-shifted-content", shift_report)
        passes("reject-shifted-audio-content", "correct sample count; audio envelope 40 ms late")

        reversed_picture = root / "reversed-picture.webm"
        ff("-copyts", "-i", webm, "-map", "0:v", "-map", "0:a", "-map_metadata", "0",
           "-vf", "reverse", "-c:v", "libvpx-vp9", "-crf", 20, "-b:v", 0,
           "-color_range", "tv", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709",
           "-c:a", "copy", "-avoid_negative_ts", "disabled", reversed_picture)
        assert decode_pcm(reversed_picture, opus=True) == decode_pcm(webm, opus=True)
        def picture_pts(path):
            output = run([ffprobe, "-v", "error", "-select_streams", "v:0", "-show_frames",
                          "-show_entries", "frame=pts", "-of", "json", path]).stdout
            return [frame["pts"] for frame in json.loads(output)["frames"]]
        assert picture_pts(reversed_picture) == picture_pts(webm)
        reversed_rgb = decode_rgb(reversed_picture, vp9=True)
        reversed_flash = max(range(FRAME_COUNT),key=lambda i: sum(reversed_rgb[i*pixels:(i+1)*pixels]))
        assert reversed_flash == FRAME_COUNT-1-CUE_FRAME and reversed_flash != flash
        picture_report = call("verify", project, reversed_picture, field="/video/sync")
        observed = picture_report["video"]["content"]["cue"]
        assert observed["expected_frame"] == flash and observed["delivered_frame"] == reversed_flash
        expected_lag = Fraction(reversed_flash-flash, FPS)
        assert observed["lag"] == q(expected_lag)
        assert picture_report["av_sync"]["content"]["audio_lag_ms"] == 0
        assert picture_report["av_sync"]["audio_minus_picture_content_lag"] == q(-expected_lag)
        assert verified["video"]["content"]["cue"]["lag"] == q(0)
        assert verified["video"]["content"]["max_tile_mean_luma_error"] <= 4
        assert picture_report["video"]["content"]["max_tile_mean_luma_error"] > 16
        assert any(issue["field"] == "/video/content" for issue in picture_report["issues"])
        assert verified["av_sync"]["audio_minus_picture_content_lag"] == q(0)
        retain("rejected-shifted-picture", picture_report, reversed_picture)
        passes("reject-shifted-picture-content", f"unchanged decoded audio; flash moved from {flash} to {reversed_flash} ({float(expected_lag)*1000:.0f} ms)")

        wrong_range = root / "range.webm"
        ff("-i", webm, "-map", "0", "-c", "copy", "-bsf:v", "vp9_metadata=color_range=pc", "-color_range", "pc", wrong_range)
        assert probe(wrong_range)["streams"][0]["color_range"] == "pc"
        retain("rejected-range", call("verify", project, wrong_range, field="/video/color/range"))
        passes("reject-swapped-range")
        missing = root / "missing.webm"
        ff("-i", webm, "-map", "0:v", "-c", "copy", missing)
        retain("rejected-missing-stream", call("verify", project, missing, field="/audio/stream"))
        passes("reject-missing-audio")
        clipped = root / "clipped.webm"
        ff("-copyts", "-i", webm, "-map", "0", "-c:v", "copy", "-af", "volume=10dB,alimiter=limit=1:level=false",
           "-c:a", "libopus", "-avoid_negative_ts", "disabled", clipped)
        clipped_report = call("verify", project, clipped, field="/audio/true_peak")
        clipped_lufs, clipped_peak = loudness(clipped)
        assert clipped_peak >= -0.5 and clipped_report["audio"]["meter"]["true_peak_dbtp"] >= -0.5
        retain("rejected-peak", clipped_report)
        passes("reject-clipped-true-peak", f"independent meter {clipped_lufs:.2f} LUFS / {clipped_peak:.2f} dBTP")
        truncated = root / "truncated.webm"
        ff("-i", webm, "-t", "1.67", "-map", "0", "-c", "copy", truncated)
        retain("rejected-tail", call("verify", project, truncated, field="/video/duration"))
        passes("reject-truncated-tail")
        doc["revision"] += 1
        project.write_text(json.dumps(doc))
        retain("rejected-project", call("verify", project, webm, field="/output/project_identity"))
        passes("reject-project-revision-mismatch")
        print(f"{count} executed, 0 failed, 0 skipped")


if __name__ == "__main__":
    main()
