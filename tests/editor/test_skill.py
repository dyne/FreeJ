"""Check embedded contracts and create a real sequence with the shipped skill."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[2]
scripts = repo / ".agents/skills/freej-edit/scripts"
sys.dont_write_bytecode = True
sys.path.insert(0, str(scripts))
from freej_edit import EditError, edit

cli = Path(sys.argv[1]).resolve()
os.environ["FREEJ_BIN"] = str(cli)
schemas = {p.name.removeprefix("editor-").removesuffix(".schema.json"): json.loads(p.read_bytes()) for p in (repo/"doc").glob("editor-*.schema.json")}
assert set(edit("schema")["names"]) == set(schemas)
for name, original in schemas.items():
    assert edit("schema", name)["schema"] == original, name
try:
    edit("schema", "missing")
except EditError as error:
    assert error.returncode == 2 and error.report["error"]["field"] == "/name"
else:
    raise AssertionError("unknown schema accepted")

media = repo / "doc/editor-demo"
with tempfile.TemporaryDirectory(prefix="FreeJ skill ") as directory:
    project = Path(directory) / "new edit.json"
    command = [sys.executable, "-B", str(scripts/"start_sequence.py"), str(project),
               "--video", str(media/"interview.mov"), "--audio", str(media/"river-bed.wav"),
               "--duration", "1/2", "--size", "80", "64"]
    subprocess.run(command, check=True)
    original = project.read_bytes()
    assert [clip["track"] for clip in json.loads(original)["clips"]] == ["video", "audio"]
    assert subprocess.run(command, capture_output=True).returncode != 0
    assert project.read_bytes() == original
    for kind, asset in (("video", "interview.mov"), ("audio", "river-bed.wav")):
        single = Path(directory) / f"{kind}.json"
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
    invalid = Path(directory) / "invalid.json"
    failure = subprocess.run([sys.executable, "-B", str(scripts/"start_sequence.py"), str(invalid),
                              "--video", str(media/"interview.mov"), "--video-stream", "99",
                              "--duration", "1/2"], capture_output=True)
    assert failure.returncode and not invalid.exists()
    assert edit("explain", project, "--frame", 3)["ok"]
    output = project.with_suffix(".mkv")
    edit("render", project, "-o", output)
    assert edit("verify", project, output, "--target", "technical")["ok"]
