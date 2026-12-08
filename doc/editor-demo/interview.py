#!/usr/bin/env python3
"""Build a FreeJ interview review directory using the installed CLI."""
import argparse
from contextlib import contextmanager
import copy
from datetime import datetime, timezone
from fractions import Fraction
import hashlib
import html
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import time


FPS, EXIT_CONTEXT, RETURN_CONTEXT = 25, 6, 10
WIDTH, HEIGHT = 640, 360
JOIN = Fraction(136, 25)
END = Fraction(9)
EXITS = (Fraction(64, 25), Fraction(66, 25))
GAINS = (0.65, 1.05)
LINES = (
    (Fraction(3,25), Fraction(12,5), "I collect sounds before sunrise."),
    (Fraction(77,25), Fraction(132,25), "The river sets the rhythm."),
    (Fraction(144,25), Fraction(216,25), "Every ripple leaves a little room."),
)


def fraction(value):
    return Fraction(value["num"], value["den"])


def q(value):
    value = Fraction(value)
    return {"num": value.numerator, "den": value.denominator}


def encode(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def identity(value):
    return hashlib.sha256(encode(value)).hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False)+"\n")


class Editor:
    def __init__(self, cli, here, output, home):
        self.cli, self.output = cli, output
        self.env = os.environ.copy()
        for name in ("DISPLAY", "WAYLAND_DISPLAY", "PIPEWIRE_REMOTE", "PULSE_SERVER", "JACK_DEFAULT_SERVER"):
            self.env.pop(name, None)
        runtime = home/"runtime"
        runtime.mkdir(mode=0o700)
        self.env.update(HOME=str(home), XDG_RUNTIME_DIR=str(runtime), SDL_VIDEODRIVER="freej-invalid-driver",
                        SDL_AUDIODRIVER="freej-invalid-driver", PATH="/no-runtime-tools")
        if (here/"brightness.so").is_file():
            path = home/".freej/plugins"
            path.mkdir(parents=True)
            shutil.copyfile(here/"brightness.so",path/"brightness.so")
        self.commands = []
        self.capabilities = self.call("capabilities")

    def call(self, *args):
        command = [str(self.cli), "edit", *map(str,args), "--json"]
        start = time.monotonic()
        utc = datetime.now(timezone.utc).isoformat()
        result = subprocess.run(command, cwd=self.output, env=self.env, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, timeout=180, check=False)
        self.commands.append({"argv":command,"cwd":str(self.output),"exit":result.returncode,"started_utc":utc,
                              "seconds":round(time.monotonic()-start,6)})
        if result.returncode:
            raise RuntimeError(f"{' '.join(map(str,args))}: {result.stdout.decode()} {result.stderr.decode()[-1500:]}")
        return json.loads(result.stdout)


class ReviewCache:
    """Content-addressed, optional cache of source reports and rendered join media."""
    def __init__(self, root, inputs):
        self.root, self.inputs = root, inputs
        if root:
            root.mkdir(parents=True, exist_ok=True)
        self.events = []

    def locate(self, kind, depends):
        key = identity({"version":1,"kind":kind,"inputs":self.inputs,"depends":depends})
        return key, self.root/key if self.root else None

    def report(self, kind, depends, build):
        key,path = self.locate(kind,depends)
        if path and path.is_file():
            envelope = json.loads(path.read_bytes())
            if identity(envelope["value"]) != envelope["sha256"]:
                raise ValueError(f"source report checksum differs at {path}")
            self.events.append({"kind":kind,"key":key,"hit":True})
            return envelope["value"]
        value = build()
        if path:
            with tempfile.NamedTemporaryFile(dir=self.root, delete=False) as pending:
                temporary = Path(pending.name)
                pending.write(encode({"sha256":identity(value),"value":value}))
            temporary.replace(path)
        self.events.append({"kind":kind,"key":key,"hit":False})
        return value

    @staticmethod
    def files(directory, manifest):
        for name,expected in manifest["files"].items():
            if name!="preview.mkv" and not (name.startswith("frame-") and name[6:-4].isdigit() and name.endswith(".bmp")):
                raise ValueError(f"invalid preview filename {name}")
            if digest(directory/name)!=expected:
                raise ValueError(f"preview cache checksum differs at {directory/name}")

    def preview(self, job, depends, output, build):
        key,path = self.locate("preview",depends)
        hit = path is not None and path.is_dir()
        if hit:
            manifest = json.loads((path/"manifest.json").read_bytes())
            self.files(path,manifest)
            output.mkdir()
            for name in manifest["files"]:
                shutil.copyfile(path/name,output/name)
        else:
            with tempfile.TemporaryDirectory(dir=output.parent) as scratch:
                bundle = Path(scratch)/"bundle"
                report = build(bundle)
                output.mkdir()
                frames = [{"frame":item["frame"],"time":item["time"],"file":item["file"]} for item in report["frames"]]
                names = ["preview.mkv",*(item["file"] for item in frames)]
                manifest = {"frames":frames,"first_frame":report["media"]["first_frame"],"end_frame":report["media"]["end_frame"],
                            "files":{name:digest(bundle/name) for name in names}}
                for name in names:
                    shutil.copyfile(bundle/name,output/name)
                if path:
                    with tempfile.TemporaryDirectory(dir=self.root) as pending:
                        staging = Path(pending)/"product"
                        staging.mkdir()
                        for name in names:
                            shutil.copyfile(bundle/name,staging/name)
                        write(staging/"manifest.json",manifest)
                        try:
                            staging.rename(path)
                        except OSError:
                            if not path.is_dir():
                                raise
                            existing = json.loads((path/"manifest.json").read_bytes())
                            self.files(path,existing)
                            if existing!=manifest:
                                raise ValueError(f"preview dependency key {key} resolved to different products")
        self.events.append({"kind":"preview","job":job,"key":key,"hit":hit,
                            "first_frame":manifest["first_frame"],"end_frame":manifest["end_frame"],
                            "dependency_digest":identity(depends)})
        return manifest


def caption(id_, text, begin, end, font, *, title=False):
    return {"id":id_,"text":text,"begin":q(begin),"end":q(end),
            "font":{"path":"DejaVuSans.ttf","sha256":font},
            "size":36 if title else 23,"wrap_width":565,"align":"left","padding":5,
            "foreground":"#faebc8ff","background":"#0b1722e8",
            "outline":{"width":0,"color":"#00000000"},
            "safe":{"left":28,"right":28,"top":25,"bottom":24},
            "transform":{"x":35,"y":110 if title else 295,"scale":q(1),"rotation":0}}


def clip(id_, asset, track, stream, at, begin, end, video=False):
    return {"id":id_,"asset":asset,"track":track,"stream":stream,"at":q(at),
            "range":{"unit":"time","start":q(begin),"end":q(end)},
            "fade_in":q(0),"fade_out":q(0),
            "transform":{"fit":"fit","rotation":0,"crop":None} if video else None}


def seed_project(effect, font, intensity, use_analysis_cache):
    project = {
        "format":"freej-edit","version":2,"id":"river-at-dawn","revision":1,
        "assets":[{"id":"interview","path":"interview.mov"},{"id":"bed","path":"river-bed.wav"}],
        "canvas":{"width":WIDTH,"height":HEIGHT},"cadence":q(FPS),
        "tracks":[{"id":"cutaway","kind":"video"},{"id":"speaker","kind":"video"},
                  {"id":"dialogue","kind":"audio"},
                  {"id":"music","kind":"audio","mix":{"gain":0.42,"duck":{"tap":"pre:dialogue","threshold":0.020,
                        "reduction":0.14,"attack":q(Fraction(8,1000)),"release":q(Fraction(28,100))}}}],
        "clips":[clip("river","interview","cutaway",0,Fraction(11,5),9,Fraction(62,5),True),
                 clip("outgoing","interview","speaker",0,0,0,END,True),
                 clip("voice","interview","dialogue",1,0,0,END),
                 clip("music-bed","bed","music",0,0,0,END)],
        "audio":{"sample_rate":48000,"channels":2,"master_gain":0.72},
        "titles":[caption("title","River at dawn",Fraction(1,5),Fraction(9,5),font,title=True),
                  *(caption(f"subtitle-{i}",line,start,end,font) for i,(start,end,line) in enumerate(LINES,1))],
        "effects":[{"id":"brightness","plugin":effect["id"],"bypass":False,"parameters":{}}],
        "audio_reactions":[{"id":"bass-pulse","target":{"kind":"effect","id":"brightness","parameter":"p1"},
                            "tap":"pre:music","feature":"band:bass","analysis":{"window":1024,"hop":256},
                            "gain":intensity,"bias":0.46,"min":0.5,"max":0.575,"attack":q(0),"release":q(0)}],
    }
    if use_analysis_cache:
        project["analysis_cache"]="analysis"
    return project


def patch(editor, project, path, operation):
    write(path,{"format":"freej-edit-patch","version":1,"expected_revision":json.loads(project.read_bytes())["revision"],
                "operations":[operation]})
    return editor.call("patch",project,"--patch",path)


def make_revision(editor, path, work, exit_time, intensity):
    request = work/(path.stem+"-request.json")
    write(request,{"at":q(exit_time),"tolerance":q(0),"intent":"preserve-dialogue",
                   "dialogue_clip":"voice","music_tap":"pre:music","limit":1})
    answer = editor.call("suggest-cuts",path,"--clip","outgoing","--request",request)
    if answer["no_match"]:
        raise ValueError(f"No acoustic gap at {exit_time}. See the dialogue index.")
    write(work/(path.stem+"-suggestion.json"),answer)
    candidate, = answer["candidates"]
    if fraction(candidate["resolved_time"])!=exit_time:
        raise ValueError("the suggestion changed the requested exact frame")
    selected=work/(path.stem+"-exit.patch.json")
    write(selected,candidate["patch"])
    write(work/(path.stem+"-exit.inverse.json"),candidate["inverse"])
    editor.call("patch",path,"--patch",selected)
    project=json.loads(path.read_bytes())
    project["audio_reactions"][0]["gain"]=intensity
    write(path,project)
    return editor.call("validate",path)


def preview_dependencies(validated, boundary, context):
    """Project this fixed recipe's dependencies onto a join with no audio boundary."""
    project = copy.deepcopy(validated["project"])
    begin, end = max(0,boundary-context),min(int(END*FPS),boundary+context+1)
    first, last = Fraction(begin,FPS),Fraction(end,FPS)
    ranges = []
    for item in project["clips"]:
        start = fraction(item["at"])
        clip_end = start+fraction(item["range"]["end"])-fraction(item["range"]["start"])
        if item["transform"] is None and (first <= start < last or first <= clip_end < last):
            raise ValueError("the recipe preview window must exclude audio start/end boundaries")
        # Audio track history, including ducking, is a whole-project dependency.
        if item["transform"] is None or start<last and first<clip_end:
            ranges.append(item)
    project["clips"]=ranges
    project["titles"]=[title for title in project["titles"] if fraction(title["begin"])<last and first<fraction(title["end"])]
    for key in ("revision","audio_reactions","analysis_cache"):
        project.pop(key,None)
    reactions = validated["resolved"]["audio_reactions"]
    return {"project":project,"first_frame":begin,"end_frame":end,
            "target_curves":[{"target":item["mapping"]["target"],"curve":item["curve"][begin:end]} for item in reactions]}


@contextmanager
def temporary_analysis(root, clean):
    if clean:
        yield
    else:
        # Keep the project-relative name stable while dropping large working
        # FFT data after the run. FreeJ can recreate the directory on demand.
        with tempfile.TemporaryDirectory(prefix=".analysis-",dir=root) as scratch:
            path = root/"analysis"
            path.symlink_to(Path(scratch).name)
            try:
                yield
            finally:
                path.unlink()


def review(root, here, cli, external_cache, fixtures, clean):
    start = time.monotonic()
    root.mkdir()
    for source,name in [(fixtures[0],"interview.mov"),(fixtures[1],"river-bed.wav"),(here/"DejaVuSans.ttf","DejaVuSans.ttf")]:
        shutil.copyfile(source,root/name)
    work = root/"decisions"
    work.mkdir()
    with tempfile.TemporaryDirectory(prefix="freej-demo-home-") as home, temporary_analysis(root,clean):
        editor=Editor(cli,here,root,Path(home))
        caps=editor.capabilities
        effect_id=("builtin:brightness" if any(item["id"]=="builtin:brightness" for item in caps["effects"])
                   else "directory:"+digest(here/"brightness.so"))
        effects=[item for item in caps["effects"] if item["id"]==effect_id]
        if len(effects)!=1:
            raise ValueError("the package needs the pinned Brightness effect")
        effect=effects[0]
        hashes={name:digest(root/name) for name in ("interview.mov","river-bed.wav","DejaVuSans.ttf")}
        libraries=sorted(path for path in (cli.parent.parent/"lib").glob("*.so.*")
                         if path.name.startswith(("libfreej.", "libav", "libsw")) and not path.is_symlink())
        runtime={"profile":caps["profile"],"delivery":caps["delivery"],"exe":caps["executable_sha256"],
                 "effect":effect["build_sha256"],"libraries":{path.name:digest(path) for path in libraries}}
        cache=ReviewCache(external_cache,{"assets":hashes,"runtime":runtime})
        for name in ("interview.mov","river-bed.wav"):
            report=cache.report("probe",name,lambda name=name: editor.call("probe",name))
            report["asset"]["path"]=str(root/name)
            write(work/(name+".probe.json"),report)
        base=root/"base.json"
        write(base,seed_project(effect,hashes["DejaVuSans.ttf"],GAINS[0],not clean))
        split=patch(editor,base,work/"split.patch.json",{"op":"split","clip":"outgoing","time":q(JOIN),"new_clip":"return"})
        write(work/"split.report.json",split)
        boundary_report=cache.report("dialogue-index",{"clip":"voice","range":q(END)},
                                     lambda: editor.call("index-boundaries",base,"--clip","voice"))
        write(work/"dialogue-boundaries.json",boundary_report)
        revisions=[]
        previews=[]
        for index,(exit_time,intensity) in enumerate(zip(EXITS,GAINS),1):
            project=root/f"revision-{index}.json"
            shutil.copyfile(revisions[-1][0] if revisions else base,project)
            validated=make_revision(editor,project,work,exit_time,intensity)
            write(work/(project.stem+"-resolved.json"),validated)
            revisions.append((project,validated))
            # The exit review begins in the dialogue pause, after the
            # sibilant end of the opening line.
            joins=(("exit","end",int(exit_time*FPS),EXIT_CONTEXT),
                   ("return","start",int(JOIN*FPS),RETURN_CONTEXT))
            for join,edge,frame,context in joins:
                depends=preview_dependencies(validated,frame,context)
                depends.update({"clip":join,"edge":edge,"context":context})
                option,clip_id=("--around-end","outgoing") if join=="exit" else ("--around","return")
                path=root/f"{project.stem}-{join}"
                build=lambda temp: editor.call("preview",project,option,clip_id,"--context-frames",context,"-o",temp)
                artifact=cache.preview(path.name,depends,path,build)
                if any(artifact[field]!=depends[field] for field in ("first_frame","end_frame")):
                    raise ValueError(f"{path.name} preview exceeded its declared cache dependency window")
                artifact.update({"revision":validated["project"]["revision"],"variant":index,"join":join,
                                 "time":q(Fraction(frame,FPS)),"cache":cache.events[-1]})
                write(path/"join.json",artifact)
                if not previews:
                    first_preview=round(time.monotonic()-start,6)
                    cold_preview_call=editor.commands[-1]["seconds"] if not artifact["cache"]["hit"] else 0
                previews.append({"directory":path.name,**artifact})
        original=revisions[0][1]["project"]
        second=revisions[1][1]["project"]
        inverse=work/"revision-2-exit.inverse.json"
        rolled_back=editor.call("patch",revisions[1][0],"--patch",inverse,"--dry-run")["project"]
        rolled_back["audio_reactions"][0]["gain"]=GAINS[0]
        if {**rolled_back,"revision":original["revision"]}!=original or second["revision"]!=original["revision"]+1:
            raise ValueError("the inverse trim and original effect gain did not restore the first revision")
        changes=work/"revision-difference.json"
        write(changes,{"before_revision":original["revision"],"after_revision":second["revision"],"round_trip":True,
                       "operations":[{"clip":"outgoing","field":"range.end","before":q(EXITS[0]),"after":q(EXITS[1])},
                                     {"reaction":"bass-pulse","field":"gain","before":GAINS[0],"after":GAINS[1]}]})
        reports=[]
        for project,_ in revisions:
            reference=root/(project.stem+".mkv")
            editor.call("render",project,"-o",reference)
            reference_report=editor.call("verify",project,reference)
            write(work/(project.stem+"-reference.qa.json"),reference_report)
            artifact=reference
            verification=reference_report
            if caps["delivery"]["webm-sdr"]["available"]:
                artifact=root/(project.stem+".webm")
                editor.call("render",project,"--preset","webm-sdr","-o",artifact)
                verification=editor.call("verify",project,artifact)
                write(work/(project.stem+"-delivery.qa.json"),verification)
            reports.append({"project":project.name,"reference":reference.name,"delivery":artifact.name,
                            "sha256":verification["artifact"]["sha256"],"qa":verification})
        analysis=editor.call("analyze",revisions[-1][0],"--tap","pre:music",*(("--cache","analysis") if not clean else ()))
        write(work/"music-analysis.json",{"tap":analysis["tap"],"settings":analysis["settings"],
            "cache":{"key":analysis["cache"]["key"],"hit":analysis["cache"]["hit"]},
            "points":len(analysis["points"]),"peak_bass":max(point["bands"]["bass"] for point in analysis["points"])})
        sheet=["<!doctype html><meta charset=utf-8><title>River at dawn</title><h1>River at dawn</h1>",
               "<p>Choose an exit, then compare the return. The second revision exits two frames later and increases the bass-driven brightness.</p>"]
        for report in reports:
            sheet.append(f'<p><a href="{report["delivery"]}">{html.escape(report["project"])} final delivery</a></p>')
        for preview in previews:
            directory=preview["directory"]
            sheet.append(f'<h2>Revision {preview["variant"]} {preview["join"]}</h2><p><a href="{directory}/preview.mkv">A/V window</a></p>')
            for frame in preview["frames"]:
                sheet.append(f'<figure><img width="320" alt="Frame {frame["frame"]}" src="{directory}/{frame["file"]}">'
                             f'<figcaption>Frame {frame["frame"]}, {fraction(frame["time"])} s</figcaption></figure>')
        (root/"contact-sheet.html").write_text("\n".join(sheet)+"\n")
        result={"ok":True,"version":1,"runtime":runtime,"assets":hashes,"host":{"system":platform.system(),
                "release":platform.release(),"machine":platform.machine()},"timing":{"first_preview_wall_seconds":first_preview,
                "first_preview_cli_seconds":cold_preview_call,"total_wall_seconds":round(time.monotonic()-start,6)},
                "cache":cache.events,"commands":editor.commands,"native_analysis_cache":analysis["cache"],
                "reviews":previews,"deliveries":reports}
        write(root/"review.json",result)
        return result


def main():
    here = Path(__file__).resolve().parent
    prefix = here.parent.parent if here.parent.name == "examples" else here / "../../../../.."
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True,help="new review directory")
    parser.add_argument("--cache",type=Path,help="optional cross-run review cache")
    parser.add_argument("--clean",action="store_true",help="skip cached analysis and preview results")
    parser.add_argument("--freej",type=Path,default=prefix/"bin/freej")
    parser.add_argument("--interview",type=Path,default=here/"interview.mov")
    parser.add_argument("--music",type=Path,default=here/"river-bed.wav")
    args=parser.parse_args()
    result=review(args.output.resolve(),here,args.freej.resolve(),
                  args.cache.resolve() if args.cache and not args.clean else None,
                  (args.interview.resolve(),args.music.resolve()),args.clean)
    print(json.dumps({"ok":True,"review":str(args.output.resolve()/"review.json"),
                      "first_preview_wall_seconds":result["timing"]["first_preview_wall_seconds"]}))


if __name__=="__main__":
    main()
