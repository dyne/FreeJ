"""Exercise the shipped skill's editor and live drawing recipes."""
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

repo = Path(__file__).resolve().parents[2]
source_skill = repo / ".agents/skills/freej"
scripts = source_skill / "scripts"
sys.dont_write_bytecode = True
sys.path.insert(0, str(scripts))
from freej_edit import EditError, edit
from keynote_fixture import create

def check_skill_tree(skill, allowed_root):
    entry = skill / "SKILL.md"
    _, meta, body = entry.read_text().split("---\n", 2)
    fields = dict(line.split(": ", 1) for line in meta.splitlines())
    assert fields["name"] == skill.name == "freej"
    triggers = fields["description"]
    assert triggers.startswith("Use whenever FreeJ is mentioned") and len(triggers) < 200
    for topic in ("live video mixing", "captions", "subtitles", "footage editing", "file rendering",
                  "Blender", "3D rendering", "3D objects", ".blend", "GLB", "glTF"):
        assert topic in triggers, topic
    assert (body.index("guide/editing-guide.md") < body.index("## Render a video")
            < body.index("## Run FreeJ live") < body.index("## Start from the media"))
    assert "references/edit-cli.md" in body.split("## Run FreeJ live", 1)[0]
    assert len(body.splitlines()) < 120
    guide = skill / "guide/editor.md"
    for doc in [entry, guide, skill / "guide/editing-guide.md", *sorted((skill / "references").glob("*.md"))]:
        for link in re.findall(r"\]\(([^ )]+)\)", doc.read_text()):
            url = urlsplit(link)
            if url.scheme:
                continue
            target = doc.parent / url.path if url.path else doc
            assert target.exists() and target.resolve().is_relative_to(allowed_root), (doc, target)
            if url.fragment:
                headings = re.findall(r"^#+ (.+)$", target.read_text(), re.MULTILINE)
                anchors = {re.sub(r"[^\w -]", "", heading.lower()).replace(" ", "-") for heading in headings}
                assert url.fragment in anchors, (doc, target, url.fragment)
    templates = skill / "guide/editor-demo/keynote"
    for name in ("project.json", "portrait.json", "trim.patch.json", "caption.patch.json"):
        assert (templates / name).resolve().is_relative_to(allowed_root)
        json.loads((templates / name).read_bytes())
    for name in ("design_text.js", "freej_edit.py", "start_sequence.py"):
        assert (skill / "scripts" / name).is_file()
    return guide


def fileset(directory):
    return {path.relative_to(directory): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in directory.rglob("*") if path.is_file()}


def check_beat_recipe(cli, skill, root):
    assets = skill / "examples/beat-sync"
    work = root / "Beat sync"
    shutil.copytree(assets, work)
    runtime = work / "runtime"
    runtime.mkdir()
    (runtime / "freej").symlink_to(cli)
    env = dict(os.environ, HOME=str(work), PATH=str(runtime),
               PIPEWIRE_RUNTIME_DIR=str(work / "no-pipewire"), PIPEWIRE_REMOTE="no-beat-capture")

    def edit_beat(*args):
        run = subprocess.run(["freej", "edit", *args, "--json"], cwd=work, env=env,
                             capture_output=True, timeout=30)
        assert run.returncode == 0, (args, run.stdout, run.stderr)
        report = json.loads(run.stdout)
        assert report["ok"], report
        return report

    validation = edit_beat("validate", "sequence.yaml")
    mappings = validation["resolved"]["audio_reactions"]
    assert len(mappings) == 2 and {mapping["event_count"] for mapping in mappings} == {12}

    def controls(frame):
        report = edit_beat("explain", "sequence.yaml", "--frame", str(frame))
        return [reaction["point"]["value"] for reaction in report["audio_reactions"]]

    assert controls(0) == controls(190) == [0.2, -58]
    start = controls(75)
    middle = controls(80)
    later = controls(85)
    assert [start[0], middle[0], later[0]] == [1, 0.2, 0.2]
    assert -58 <= start[1] < middle[1] < later[1] < 42
    edit_beat("render", "sequence.yaml", "-o", "beat-sync.mkv")
    verified = edit_beat("verify", "sequence.yaml", "beat-sync.mkv")
    assert verified["video"]["decoded_frames"] == 200 and verified["audio"]["decoded_samples"] == 384000

    run = subprocess.run(["freej", "-s", "192x120", "-j", "file-show.js"], cwd=work,
                         env=dict(env, SDL_VIDEODRIVER="dummy"),
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=15)
    assert run.returncode == 1, run.stdout
    assert "Played 8.0 seconds of file time and received 12 beats." in run.stdout.splitlines(), run.stdout
    print("Beat sync: native edit validation, two mapped controls, render, verify and file callbacks without capture")
    return work


def check_native_recipe(cli, skill, guide, root):
    walkthrough = guide.read_text().split("### Assemble and revise the keynote\n", 1)[1]
    walkthrough = walkthrough.split("### Playback controls\n", 1)[0]
    fenced = re.findall(r"```sh\n(.*?)\n```", walkthrough, re.DOTALL)
    generation, setup, *steps = fenced
    assert 'tests/editor/keynote_fixture.py "Keynote source" --portrait' in generation
    raw = root / "Keynote source"
    create(raw, portrait=True)
    assets_before = fileset(raw)
    subprocess.run(["/bin/sh", "-ec", setup], cwd=root,
                   env=dict(os.environ, SKILL=str(skill)), check=True, timeout=15)
    work = root / "Keynote edit"
    project = work / "project.json"
    source = work / "source"
    source_before = fileset(source)
    assert set(source_before) == set(map(Path, (
        "keynote.mkv", "slide.mkv", "DejaVuSans.ttf", "glossary.srt",
        "portrait-layout/upper.png", "portrait-layout/lower.png")))
    assert all(assets_before[name] == value for name, value in source_before.items())
    outputs_before = fileset(work)
    only_cli = root / "runtime"
    only_cli.mkdir()
    (only_cli / "freej").symlink_to(cli)
    env = dict(os.environ, PATH=str(only_cli), SDL_VIDEO_DRIVER="invalid-for-headless-test")
    assert shutil.which("freej", path=env["PATH"]) and not shutil.which("ffmpeg", path=env["PATH"])
    help_lines = subprocess.check_output(["freej", "edit", "--help"], cwd=work, env=env, text=True)
    native_help = {}
    for line in help_lines.splitlines():
        match = re.match(r"\s+freej edit (\S+)(.*)", line)
        if match:
            name, usage = match.groups()
            native_help.setdefault(name, set()).update(re.findall(r"--[a-z-]+", usage))
    reference = (skill / "references/edit-cli.md").read_text()
    documented = re.findall(r"^\| `([a-z-]+)` \|", reference, re.MULTILINE)
    assert sorted(documented) == sorted(native_help), (documented, list(native_help))
    for name in native_help:
        assert "--json" in native_help[name], name

    def call(command, *, error=None):
        result = subprocess.run(command, cwd=work, env=env, capture_output=True, timeout=30)
        if command[-1] == "--help":
            assert result.returncode == 0
            return None
        report = json.loads(result.stdout)
        if error:
            assert result.returncode != 0 and report["error"]["code"] == error, report
        else:
            assert result.returncode == 0 and report["ok"], (command, report, result.stderr)
        return report

    reports = {}
    play = []
    for phase in steps:
        for line in phase.splitlines():
            command = shlex.split(line)
            verb = command[2]
            if verb == "--help":
                call(command)
                continue
            assert {flag for flag in command[3:] if flag.startswith("--")} <= native_help[verb], command
            if verb == "play":
                play.append(command[3:])
            else:
                reports.setdefault(verb, []).append(call(command))
        if len(play) == 1:
            document = json.loads(project.read_bytes())
            assert document["revision"] == 2
            document["layouts"][1]["title_placements"][0]["y"] = 1530
            document["revision"] = 3
            project.write_text(json.dumps(document) + "\n")
            scene = work / "portrait.json"
            layout = json.loads(scene.read_bytes())
            next(node for node in layout["root"]["children"]
                 if node["id"] == "caption-region")["overlay"]["y"] = 1400
            scene.write_text(json.dumps(layout) + "\n")
    assert play == [
        ["project.json", "--layout", "Landscape", "--start", "00:00:03", "--pause-at", "00:00:13"],
        ["project.json", "--layout", "Portrait", "--start", "00:00:03", "--pause-at", "00:00:03"],
        ["project.json", "--layout", "Portrait", "--start", "00:00:13", "--pause-at", "00:00:13"],
    ]
    assert [r["project"]["revision"] for r in reports["validate"]] == [1, 3]
    assert reports["capabilities"][0]["delivery"]["reference"]["available"]
    recording, slide = reports["probe"]
    assert [(s["index"], s["type"]) for s in recording["streams"]] == [(0, "video"), (1, "audio")]
    assert [(s["index"], s["type"]) for s in slide["streams"]] == [(0, "video")]
    assert reports["import-srt"][0]["source_sha256"] == source_before[Path("glossary.srt")]
    assert "stage" in reports["layout"][0]["boxes"]
    assert [r["revision"] for r in reports["patch"]] == [2, 2, 4, 4]
    assert [r["applied"] for r in reports["patch"]] == [False, True, False, True]
    assert reports["patch"][1]["resolved"]["duration"] == {"num": 82, "den": 5}
    old_layouts, new_layouts = [r["resolved"]["layouts"] for r in reports["validate"]]
    assert [entry["id"] for entry in new_layouts] == ["Landscape", "Portrait"]
    assert old_layouts[0] == new_layouts[0]
    assert new_layouts[1]["video"][0]["destination"]["box"] == "stage"
    assert new_layouts[1]["titles"][0]["painted_bounds"]["y"] > 1530
    assert new_layouts[1]["subtitle_style"]["safe_area"]["y"] == 1450
    caption = reports["explain"][-1]["subtitles"][0]
    assert caption["cue"]["begin"] == {"num": 5770, "den": 1}
    assert caption["cue"]["id"] == "srt-1"
    assert caption["caption"]["text"] == "BIP SHRINCS and BIP SHRINCS."
    assert set(fileset(work)) == set(outputs_before) | {Path(".project.json.freej-lock")}

    revision_four = project.read_bytes()
    call(["freej", "edit", "patch", project.name, "--patch", "caption.patch.json", "--json"],
         error="stale_revision")
    assert project.read_bytes() == revision_four
    assert fileset(source) == source_before
    validation = call(["freej", "edit", "validate", project.name, "--json"])
    suggestions = call(["freej", "edit", "suggest-captions", project.name,
                        "--attachment", "keynote-captions", "--json"])
    assert validation["project"]["revision"] == suggestions["expected_revision"] == 4
    next_cue = next(entry for entry in suggestions["suggestions"] if entry["cue"]["id"] == "srt-2")
    (work / "reviewed.patch.json").write_text(json.dumps({
        "format": "freej-edit-patch", "version": 1, "expected_revision": suggestions["expected_revision"],
        "operations": [next_cue["operation"]],
    }))
    retry = ["freej", "edit", "patch", project.name, "--patch", "reviewed.patch.json", "--json"]
    assert call([*retry, "--dry-run"])["applied"] is False
    assert project.read_bytes() == revision_four
    assert call(retry)["revision"] == 5
    assert fileset(source) == source_before and fileset(raw) == assets_before
    # Existing file-preview values and project filenames are not selectors.
    literal_project = work / "--show"
    literal_project.write_bytes(project.read_bytes())
    preview = call(["freej", "edit", "preview", literal_project.name, "--around", "Slide",
                    "--context-frames", "1", "-o", "--screen", "--json"])
    assert preview["ok"] and (work / "--screen" / "preview.mkv").is_file()
    print("Native recipe, layout and caption observations, and stale-revision recovery passed")

def check_embedded_schemas():
    schemas = {
        path.name.removeprefix("editor-").removesuffix(".schema.json"): json.loads(path.read_bytes())
        for path in (repo / "doc").glob("editor-*.schema.json")
    }
    assert set(edit("schema")["names"]) == set(schemas)
    for name, original in schemas.items():
        assert edit("schema", name)["schema"] == original, name
    try:
        edit("schema", "missing")
    except EditError as error:
        assert error.returncode == 2 and error.report["error"]["field"] == "/name"
    else:
        raise AssertionError("unknown schema accepted")


def check_native_assembly(directory):
    work = directory / "Native assembly"
    work.mkdir()
    shutil.copyfile(repo/"doc/editor-demo/interview.mov",work/"interview.mov")
    only_cli = work/"runtime"
    only_cli.mkdir()
    (only_cli/"freej").symlink_to(cli)
    env = dict(os.environ,PATH=str(only_cli),SDL_VIDEO_DRIVER="invalid-for-headless-test")
    section = (source_skill/"SKILL.md").read_text().split("## Start from the media",1)[1]
    recipe = section.split("```sh\n",1)[1].split("```",1)[0].strip().splitlines()
    assert len(recipe) == 5
    reports = []
    original = None
    for line in recipe[:-1]:
        result = subprocess.run([*shlex.split(line), "--json"],env=env,cwd=work,capture_output=True,timeout=30)
        answer = json.loads(result.stdout)
        assert result.returncode == 0 and answer["ok"], (line,answer,result.stderr)
        reports.append(answer)
        if len(reports)==1:
            original=(work/"rough.yaml").read_bytes()
        elif len(reports)==2:
            assert (work/"rough.yaml").read_bytes()==original and answer["dry_run"] and not answer["applied"]
    assert reports[1]["project"] == reports[2]["project"] and reports[1]["inverse"] == reports[2]["inverse"]
    assert reports[-1]["revision"] == 3 and len(reports[-1]["project"]["assets"]) == 1
    assert [c["id"] for c in reports[-1]["project"]["clips"]] == ["video-1","audio-1","video-2","audio-2"]
    assert recipe[-1] == "freej edit preview rough.yaml --screen"
    from native_append_fixture import screen
    screen(cli,work/"rough.yaml",work/"screen-evidence",
           pause="00:00:03",title="video-2 source 00:00:03.000")
    undo = work/"undo.json"
    undo.write_text(json.dumps(reports[-1]["inverse"]))
    result = subprocess.run([str(cli),"edit","patch",str(work/"rough.yaml"),"--patch",str(undo),"--json"],
                            env=env,cwd=work,capture_output=True,timeout=30)
    assert result.returncode == 0 and json.loads(result.stdout)["revision"] == 4
    render_doc = (source_skill/"references/edit-cli.md").read_text().split("## Render a video", 1)[1]
    recipe = render_doc.split("```sh\n", 1)[1].split("```", 1)[0]
    commands = [shlex.split(line) for line in recipe.splitlines()]
    assert [command[:3] for command in commands] == [
        ["freej", "edit", verb] for verb in ("capabilities", "validate", "render", "verify")
    ]
    for command in commands:
        result = subprocess.run([*command, "--json"], env=env, cwd=work, capture_output=True, timeout=30)
        assert result.returncode == 0 and json.loads(result.stdout)["ok"], (command, result.stderr, result.stdout)
    assert (work/"delivery.mkv").stat().st_size > 0
    print("Native first edit: create, append, screen review, inverse, render and verify passed")


def check_python_starter(directory):
    media = repo / "doc/editor-demo"
    project = directory / "new edit.json"
    command = [sys.executable, "-B", str(scripts/"start_sequence.py"), str(project),
               "--video", str(media/"interview.mov"), "--audio", str(media/"river-bed.wav"),
               "--duration", "1/2", "--size", "80", "64"]
    subprocess.run(command, check=True)
    original = project.read_bytes()
    assert [clip["track"] for clip in json.loads(original)["clips"]] == ["video", "audio"]
    assert subprocess.run(command, capture_output=True).returncode != 0
    assert project.read_bytes() == original
    for kind, asset in (("video", "interview.mov"), ("audio", "river-bed.wav")):
        single = directory / f"{kind}.json"
        starter = [sys.executable, "-B", str(scripts/"start_sequence.py"), str(single),
                   f"--{kind}", str(media/asset), "--duration", "1/2"]
        subprocess.run(starter, check=True)
        assert [c["track"] for c in json.loads(single.read_bytes())["clips"]] == [kind]
        if kind == "audio":
            soundtrack = single.with_suffix(".mkv")
            edit("render", single, "-o", soundtrack)
            report = edit("verify", single, soundtrack, "--target", "technical")
            assert report["video"]["black"]["intentional_frames"] == report["video"]["decoded_frames"] == 13
            assert report["audio"]["decoded_samples"] == 24000
            if edit("capabilities")["delivery"]["webm-sdr"]["available"]:
                delivery = single.with_suffix(".webm")
                edit("render", single, "--preset", "webm-sdr", "-o", delivery)
                assert edit("verify", single, delivery, "--target", "technical")["ok"]
    invalid = directory / "invalid.json"
    failure = subprocess.run([sys.executable, "-B", str(scripts/"start_sequence.py"), str(invalid),
                              "--video", str(media/"interview.mov"), "--video-stream", "99",
                              "--duration", "1/2"], capture_output=True)
    assert failure.returncode and not invalid.exists()
    assert edit("explain", project, "--frame", 3)["ok"]
    output = project.with_suffix(".mkv")
    edit("render", project, "-o", output)
    assert edit("verify", project, output, "--target", "technical")["ok"]


def check_drawing_recipes(cli, script_test, directory):
    directory.mkdir()
    # Launch the unmodified study through the public host from a directory
    # with no skill assets. The native harness samples its SDL viewport.
    hatch = scripts / "hatch-study.js"
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", HOME=directory)
    live = subprocess.run(
        [cli, "-c", "-D", "1", "-s", "320x180", "-j", hatch],
        cwd=directory, env=env, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, text=True, timeout=15,
    )
    assert live.returncode == 1, live.stdout
    assert "Hatch study rendered 48 frames" in live.stdout.splitlines(), live.stdout

    def sample_script(name, source, changes=()):
        for setting, initial, value in changes:
            declaration = f"const {setting} = {initial};"
            assert source.count(declaration) == 1, declaration
            source = source.replace(declaration, f"const {setting} = {value};")
        study = Path(directory) / f"{name}.js"
        study.write_text(source)
        frame = study.with_suffix(".pixels")
        subprocess.run([script_test, "sample-frame", study, frame],
                       cwd=directory, env=env, timeout=15, check=True)
        data = frame.read_bytes()
        assert len(data) == 320 * 180 * 4
        return data

    def sample(name, changes=()):
        return sample_script(name, hatch.read_text(), changes)

    blank = sample("paper", [("lastFrame", 47, 4)])
    dense = sample("dense")
    sparse = sample("sparse", [("spacing", 4, 8)])
    partial_settings = [("lastFrame", 47, 16)]
    partial = sample("partial", partial_settings)
    repeat = sample("repeat", partial_settings)
    other_seed = sample("other-seed", partial_settings + [("seed", 1207, 42)])
    paper = blank[:4]

    def ink_pixels(frame):
        return {offset for offset in range(0, len(frame), 4)
                if frame[offset:offset + 4] != paper}

    assert blank == paper * (320 * 180) and sum(paper) > 255
    assert partial == repeat
    assert partial != other_seed
    dense_ink, sparse_ink, partial_ink = map(ink_pixels, [dense, sparse, partial])
    assert partial_ink and partial_ink < dense_ink
    assert sparse_ink and sparse_ink < dense_ink
    print(f"Hatch study coverage: dense={len(dense_ink)}, sparse={len(sparse_ink)}, "
          f"partial={len(partial_ink)}; repeated seed and frame matched")

    skill = scripts.parent
    handbook = (skill / "SKILL.md").read_text()
    assert "references/drawing.md#run-the-installed-hatch-study" in handbook
    assert "references/drawing.md#play-the-installed-fingerprint-show" in handbook
    fingerprint = scripts / "fingerprint-show.js"
    show = subprocess.run(
        [cli, "edit", "preview", "--show", fingerprint, "--screen"],
        cwd=directory, env=env, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, text=True, timeout=15,
    )
    assert show.returncode == 1, show.stdout
    assert "Fingerprint show rendered 80 frames" in show.stdout.splitlines(), show.stdout
    assert "encoder" not in show.stdout.lower(), show.stdout

    guard = directory / "recording-request.js"
    guard.write_text('''
const enc = new VideoEncoder(50, 64000, 0, 0);
if (register_encoder(enc)) throw new Error("encoder activated in rehearsal");
if (enc.start_filesave("forbidden.ogg")) throw new Error("recording activated in rehearsal");
if (enc.start_stream()) throw new Error("stream activated in rehearsal");
echo("Rehearsal output guards observed");
quit();
''')
    guarded = subprocess.run([cli, "edit", "preview", "--show", guard, "--screen"],
                             cwd=directory, env=env, capture_output=True, text=True, timeout=15)
    assert guarded.returncode == 1, (guarded.stdout, guarded.stderr)
    assert "Rehearsal output guards observed" in guarded.stdout, (guarded.stdout, guarded.stderr)
    for operation in ("encoder activation", "file recording", "streaming"):
        assert f"Screen rehearsal: native {operation} is disabled" in guarded.stderr, guarded.stderr
    assert not (directory / "forbidden.ogg").exists()
    assert "starting stream" not in guarded.stderr and "initializing encoder" not in guarded.stderr
    for arguments in (["missing.json", "--screen", "-o", "forbidden.mkv"],
                      ["--show", "missing.js", "--screen", "-o", "forbidden.ogg"],
                      ["--show", "missing.js", "--screen", "--layout", "Portrait"],
                      ["missing.json", "--screen", "--screen"]):
        conflict = subprocess.run([cli, "edit", "preview", *arguments, "--json"], cwd=directory,
                                  env=env, capture_output=True, text=True, timeout=5)
        report = json.loads(conflict.stdout)
        assert conflict.returncode == 2 and report["error"]["field"] == "/arguments", report
    assert not (directory / "forbidden.mkv").exists()
    long_directory = directory
    for _ in range(3):
        long_directory /= "long-rehearsal-" + "x" * 170
    long_directory.mkdir(parents=True)
    long_show = long_directory / "exact-show.js"
    assert len(str(long_show).encode()) > 511
    long_show.write_text('echo("Exact long rehearsal path"); quit();\n')
    truncated_show = Path(str(long_show)[:511])
    truncated_show.write_text('echo("WRONG truncated rehearsal path"); quit();\n')
    exact = subprocess.run([cli, "edit", "preview", "--show", long_show, "--screen"],
                           cwd=directory, env=env, capture_output=True, text=True, timeout=15)
    assert exact.returncode == 1 and "Exact long rehearsal path" in exact.stdout, (exact.stdout, exact.stderr)
    assert "WRONG truncated rehearsal path" not in exact.stdout, exact.stdout
    print("PASS trusted show rehearsal, recording/stream guards and incompatible options before input loading")

    source = fingerprint.read_text()

    def pose(name, frame, changes=()):
        return sample_script(name, source, [("scoreFrames", 80, frame + 1), *changes])

    def ink_mask(frame, rgb):
        # The SDL sampling viewport stores BGRA, with alpha owned by the mixer.
        bgr = bytes.fromhex(rgb)[::-1]
        return {offset for offset in range(0, len(frame), 4) if frame[offset:offset + 3] == bgr}

    opening = pose("fingerprint-opening", 0)
    half = pose("fingerprint-half", 22)
    peak = pose("fingerprint-peak", 50)
    rest = pose("fingerprint-rest", 68)
    quiet = pose("fingerprint-quiet", 50, [("accentPixels", 9, 3)])
    reduced = [("reducedMotion", "false", "true")]
    still_open = pose("fingerprint-still-opening", 0, reduced)
    still_peak = pose("fingerprint-still-peak", 50, reduced)

    key, rust, tip = "182b31", "bc4628", "fbb550"
    assert not any(ink_mask(opening, color) for color in (key, rust, tip))
    assert ink_mask(half, tip) and not ink_mask(peak, tip) and not ink_mask(rest, tip)
    assert 0 < len(ink_mask(half, key)) < len(ink_mask(rest, key))
    assert ink_mask(peak, key) == ink_mask(quiet, key) == ink_mask(rest, key)
    rest_rust, quiet_rust, peak_rust = (ink_mask(frame, rust) for frame in (rest, quiet, peak))
    assert rest_rust and quiet_rust and peak_rust
    assert max(offset // 4 % 320 for offset in peak_rust) > max(offset // 4 % 320 for offset in quiet_rust)
    assert still_open == still_peak
    for color in (key, rust, tip):
        assert ink_mask(still_peak, color) == ink_mask(rest, color)
    print("Fingerprint show: opening, tip, both plate roles, quieter beat and reduced motion passed")


def check_geometry_cues(cli, script_test, directory):
    directory.mkdir()
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", HOME=str(directory))
    original = (scripts / "fingerprint-show.js").read_text()

    def host(name, source):
        script = directory / (name + ".js")
        script.write_text(source)
        result = subprocess.run([cli, "-c", "-D", "1", "-s", "320x180", "-j", script],
                                cwd=directory, env=env, capture_output=True, text=True, timeout=30)
        assert result.returncode == 1, (result.stdout, result.stderr)
        return result.stdout

    def save(name, samples=None, seed=1207):
        source = original.replace('const exportPath = "";', f'const exportPath = "{name}.json";')
        source = source.replace("const seed = 1207;", f"const seed = {seed};")
        if samples is not None:
            source = source.replace("const controlSamples = null;", f"const controlSamples = {json.dumps(samples)};")
        output = host(name, source)
        path = directory / (name + ".json")
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        assert f"Fingerprint cue saved {name}.json sha256={digest}" in output, output
        return path, digest

    first, digest = save("score-a")
    second, repeat_digest = save("score-b")
    assert first.read_bytes() == second.read_bytes() and digest == repeat_digest
    changed, _ = save("other-seed", seed=42)
    assert changed.read_bytes() != first.read_bytes()
    cue = json.loads(first.read_bytes())
    assert cue["seed"] == 1207 and cue["layers"] == ["paper", "fingerprint"]
    assert cue["alpha"] == "straight-rgba8" and len(cue["paths"]) == 16
    assert len(cue["frames"]) == 80 and cue["cadence"] == {"num": 24, "den": 1}
    samples = [dict(reveal=r, displacement=d) for r, d in
               [(1, 0), (0.5, 6), (0, -6), (0.7, -3), (0.25, 2)]]
    captured, captured_digest = save("captured", samples)
    captured_again, _ = save("captured-again", samples)
    assert captured.read_bytes() == captured_again.read_bytes()
    assert [f["controls"]["reveal"] for f in json.loads(captured.read_bytes())["frames"]] == [s["reveal"] for s in samples]

    def sample(name, source):
        script = directory / (name + ".js")
        script.write_text(source)
        pixels = directory / (name + ".pixels")
        subprocess.run([script_test, "sample-frame", script, pixels], cwd=directory,
                       env=env, check=True, timeout=30)
        data = pixels.read_bytes()
        assert len(data) == 320 * 180 * 4
        return data

    def replay(name, path, identity, order, reject=False):
        invalid = f'''try {{ layers[1].cueFrame("{path.name}", "0".repeat(64), 0, 1); }}
catch (e) {{ echo("Rejected cue kept previous drawing"); }}''' if reject else ""
        return sample(name, f'''
const screen = new Screen();
const layers = [new GeometryLayer(320,180), new GeometryLayer(320,180)];
set_clear_all();
for (const layer of layers) {{ screen.add_layer(layer); layer.set_blit("SRCALPHA"); }}
for (const frame of {json.dumps(order)}) {{
    for (let l=0; l<layers.length; ++l) layers[l].cueFrame("{path.name}", "{identity}", frame, l);
    {invalid}
    run();
}}
quit();
''')

    for frame in (0, 22, 50, 68):
        direct = sample(f"direct-{frame}", original.replace("const scoreFrames = 80;", f"const scoreFrames = {frame+1};"))
        assert replay(f"readback-{frame}", first, digest, [frame]) == direct, frame
    assert replay("backward-repeat", first, digest, [68, 50, 22, 0, 22]) == replay("same-22", first, digest, [22])
    assert replay("rejected-readback", first, digest, [22], reject=True) == replay("same-22-again", first, digest, [22])
    direct = sample("captured-direct", original.replace("const controlSamples = null;", f"const controlSamples = {json.dumps(samples)};"))
    assert replay("captured-reverse", captured, captured_digest, [4, 3, 0, 1, 4]) == direct

    # All malformed requests fail before creating output or changing a loaded layer.
    # Keep one existing file to prove no-clobber behavior independently of validation.
    before = first.read_bytes()
    tests = '''
const cases = [
    c => c.version = 2,
    c => c.frames[0].layers[1] = [["clear",0],["stroke",0,1,32768,0,255]],
    c => c.frames[0].layers[1] = [["clear",0],["stroke",0,1,32767,32767,255]],
    c => c.frames[0].layers[1] = [["clear",0],["stroke",0,1,null,0,255]],
    c => c.frames[0].layers[1] = Array.from({length:65537}, () => ["clear",0]),
    c => c.frames = Array.from({length:4097}, () => c.frames[0]),
    c => c.frames[0].layers[1] = [["script","quit()"]],
    c => c.frames[0].layers[1] = [["circle_fill",1,1,1,255]],
    c => c.frames[0].controls.reveal = "device",
    c => c.frames[0].layers[1] = [["clear",0],["stroke",999,1,0,0,255]]
];
let rejected = 0;
for (let i=0; i<cases.length; ++i) {
    const c = JSON.parse(JSON.stringify(base)); cases[i](c);
    try { layer.exportCue(`invalid-${i}.json`, JSON.stringify(c)); }
    catch (e) { ++rejected; }
}
for (const path of ["../escape.json", "/tmp/absolute-cue.json", "./dot.json", "score-a.json", "linked/escape.json"]) {
    try { layer.exportCue(path, JSON.stringify(base)); }
    catch (e) { ++rejected; }
}
for (const [hash,frame,index] of [["0".repeat(64),0,0], [identity,80,0], [identity,0,2]]) {
    try { layer.cueFrame("score-a.json", hash, frame, index); }
    catch (e) { ++rejected; }
}
if (rejected !== 18) throw new Error(`expected 18 rejections, got ${rejected}`);
echo("Geometry cue rejected 18 malformed/publication/readback requests");
quit();
'''
    (directory / "linked").symlink_to(directory.parent, target_is_directory=True)
    output = host("reject-cues", "const layer = new GeometryLayer(320,180);\nconst base = " + first.read_text() +
                  ";\nconst identity = " + json.dumps(digest) + ";\n" + tests)
    assert "Geometry cue rejected 18 malformed/publication/readback requests" in output, output
    assert first.read_bytes() == before
    assert not list(directory.glob("invalid-*.json"))
    assert not (directory.parent / "escape.json").exists()
    print("Geometry cues: seeded bytes, captured reverse controls, native readback and 18 rejection cases passed")


if __name__ == "__main__":
    cli = Path(sys.argv[1]).resolve()
    script_test = Path(sys.argv[2]).resolve()
    os.environ["FREEJ_BIN"] = str(cli)
    guide = check_skill_tree(source_skill, repo)
    check_embedded_schemas()
    with tempfile.TemporaryDirectory(prefix="FreeJ skill ") as directory:
        root = Path(directory)
        check_python_starter(root)
        check_native_recipe(cli, source_skill, guide, root)
        check_native_assembly(root)
        check_beat_recipe(cli, source_skill, root)
        check_drawing_recipes(cli, script_test, root / "Drawing recipes")
        check_geometry_cues(cli, script_test, root / "Geometry cues")
    if runtime := os.environ.get("FREEJ_TEST_RUNTIME_ROOT"):
        from test_transition_walkthrough import check
        check(Path(runtime), Path(os.environ["FREEJ_TEST_RUNTIME_EVIDENCE"]))
