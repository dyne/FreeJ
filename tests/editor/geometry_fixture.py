"""One pinned fingerprint over independent constant RGB and PCM source media."""
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
from test_probe import run

REPO = Path(__file__).resolve().parents[2]
ORDER = [1, 23, 51, 69, 23, 1, 69, 51, 51]
q = lambda n, d=1: {"num": n, "den": d}


def create(cli, root):
    root.mkdir(parents=True, exist_ok=True)
    source = (REPO / ".agents/skills/freej-edit/scripts/fingerprint-show.js").read_text()
    script = root / "export.js"
    script.write_text(source.replace('const exportPath = "";', 'const exportPath = "fingerprint.json";'))
    result = subprocess.run([cli, "-c", "-D", "1", "-s", "320x180", "-j", script], cwd=root,
                            env=dict(os.environ, SDL_VIDEODRIVER="dummy"), capture_output=True, timeout=30)
    assert result.returncode == 1 and b"Fingerprint cue saved" in result.stdout, (result.stdout, result.stderr)
    path = root / "fingerprint.json"
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=c=0x172d43:s=320x180:r=24:d=4,format=rgb24",
         "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=4", "-c:v", "ffv1",
         "-c:a", "pcm_f32le", "-threads", "1", root / "source.mkv"])
    # Keep one RGB oracle obtained independently through the system decoder.
    base = run(["ffmpeg", "-v", "error", "-i", root / "source.mkv", "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]).stdout
    assert base == base[:3] * (320*180)
    clips = []
    for kind, stream in [("video",0),("audio",1)]:
        clips.append(dict(id=kind+"-clip", asset="source", track=kind, stream=stream, at=q(0),
                          range={"unit":"frames","start":0,"end":96} if kind=="video" else
                                {"unit":"time","start":q(0),"end":q(4)}, fade_in=q(0), fade_out=q(0),
                          transform={"fit":"fill","rotation":0,"crop":None} if kind=="video" else None))
    doc = dict(format="freej-edit",version=2,id="cue-sequence",revision=1,
               assets=[dict(id="source",path="source.mkv")], tracks=[dict(id=k,kind=k) for k in ("video","audio")],
               clips=clips,cadence=q(24),audio=dict(sample_rate=48000,channels=1),
               layouts=[dict(id="Landscape",canvas=dict(width=320,height=180)),
                        dict(id="Portrait",canvas=dict(width=180,height=320))],default_layout="Landscape",
               geometry_cues=[dict(id="fingerprint",path=path.name,sha256=digest,at=q(1,24),
                                   range=dict(start=0,end=80),layers=[1],fit="fit")])
    project=root/"project.json"
    save(project,doc)
    return project,doc,base,source


def save(path, doc):
    path.write_text(json.dumps(doc)+"\n")


def without_cue(project, doc):
    plain=copy.deepcopy(doc)
    del plain["geometry_cues"]
    path=project.with_name("plain.json")
    save(path,plain)
    return path
