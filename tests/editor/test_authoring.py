"""Check the editing CLI for people and native YAML projects."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import textwrap


def check(cli, samples):
    with tempfile.TemporaryDirectory(prefix="FreeJ authoring ") as directory:
        work = Path(directory)
        for name in ("A.mov", "B.mov", "join.json", "join.yaml", "unknown-plugin.json"):
            shutil.copyfile(samples / name, work / name)

        def run(*command, expected=0):
            result = subprocess.run(command, cwd=work, text=True, capture_output=True, timeout=30)
            assert result.returncode == expected, (command, result.returncode, result.stdout, result.stderr)
            return result

        help_text = run(cli, "edit", "--help").stdout
        headings = ("Create and change a project", "Inspect a project or source",
                    "Preview an edit", "Export and check a delivery")
        positions = [help_text.index(heading) for heading in headings]
        assert positions == sorted(positions) and "YAML (.yaml or .yml)" in help_text

        plain = run(cli, "edit", "validate", "join.json", "--preset", "reference")
        assert plain.stdout.splitlines() == ['id: "two-shot-wipe"', 'ok: true', 'preset: "reference"', 'revision: 1']
        assert 'name: "sequence"' in run(cli, "edit", "schema", "sequence").stdout
        assert "effects:\n" in run(cli, "edit", "capabilities").stdout
        assert "streams:\n" in run(cli, "edit", "probe", "A.mov").stdout
        original = json.loads((work / "join.json").read_text())
        report = json.loads(run(cli, "edit", "validate", "join.json", "--json").stdout)
        assert report["project"] == original
        invalid = run(cli, "edit", "validate", "unknown-plugin.json", expected=2)
        transition = json.loads((work / "unknown-plugin.json").read_text())["transitions"][0]["id"]
        assert f'item: "{transition}"' in invalid.stdout
        assert 'field: "/transitions/0/plugin"' in invalid.stdout
        assert "freej edit capabilities" in invalid.stdout
        error = json.loads(run(cli, "edit", "validate", "unknown-plugin.json", "--json", expected=2).stdout)
        assert error == {"ok": False, "error": {"code": "unavailable_effect", "field": "/transitions/0/plugin",
                                               "message": "stable plugin ID is not installed"}}
        (work / "broken.json").write_text('{"clips": [}')
        assert "Check commas, brackets and quotes" in run(
            cli, "edit", "validate", "broken.json", expected=2).stdout
        print("PASS grouped help, default YAML reports and explicit JSON diagnostics")

        yaml = (work / "join.yaml").read_text()
        yaml_report = json.loads(run(cli, "edit", "validate", "join.yaml", "--json").stdout)
        assert yaml_report["project"] == original
        details = json.loads(run(cli, "edit", "explain", "join.yaml", "--frame", "15", "--json").stdout)
        assert details["mixers"][0]["progress_value"] == 0.5
        run(cli, "edit", "render", "join.yaml", "-o", "yaml-edit.mkv", "--json")
        verified = json.loads(run(cli, "edit", "verify", "join.yaml", "yaml-edit.mkv",
                                  "--target", "technical", "--json").stdout)
        assert verified["video"]["decoded_frames"] == 30
        assert (work / "join.yaml").read_text() == yaml

        alternate = work / "handwritten.yml"
        alternate.write_text(yaml.replace("id: two-shot-wipe", """id: 'été #1: FreeJ''s wipe'"""))
        report = json.loads(run(cli, "edit", "validate", alternate.name, "--json").stdout)
        assert report["project"]["id"] == "été #1: FreeJ's wipe"
        alternate.write_text(yaml.replace("id: two-shot-wipe", 'id: "123" # keep this as text'))
        report = json.loads(run(cli, "edit", "validate", alternate.name, "--json").stdout)
        assert report["project"]["id"] == "123"
        alternate.write_text(yaml.replace("id: two-shot-wipe", "id: on"))
        assert json.loads(run(cli, "edit", "validate", alternate.name, "--json").stdout)["project"]["id"] == "on"
        print("PASS native YAML agrees with JSON through validation, timeline resolution and delivery")

        patch_file = work / "turn.json"
        transition = original["transitions"][0] | {"plugin": "builtin:sleid0r_wipe-right"}
        patch_file.write_text(json.dumps({
            "format": "freej-edit-patch", "version": 1, "expected_revision": 1,
            "operations": [{"op": "update_transition", "id": "wipe", "value": transition}],
        }))
        patched = run(cli, "edit", "patch", alternate.name, "--patch", patch_file.name).stdout
        assert "applied: true\n" in patched
        assert not alternate.read_text().startswith("{")
        updated = json.loads(run(cli, "edit", "validate", alternate.name, "--json").stdout)["project"]
        assert updated["revision"] == 2 and updated["transitions"] == [transition]
        inverse = patched.split("\ninverse:\n", 1)[1]
        end = next(index for index, line in enumerate(inverse.splitlines()) if not line.startswith(" "))
        (work / "undo.yaml").write_text(textwrap.dedent("\n".join(inverse.splitlines()[:end]))+"\n")
        undone = json.loads(run(cli, "edit", "patch", alternate.name, "--patch", "undo.yaml", "--json").stdout)
        assert undone["revision"] == 3 and undone["project"]["transitions"] == original["transitions"]
        created = json.loads(run(cli, "edit", "create", "new", "--video", "A.mov",
                                   "--frames", "5:20", "--fps", "25", "--size", "32", "16", "--json").stdout)
        assert not (work / "new.yaml").read_text().startswith("{")
        assert json.loads(run(cli, "edit", "validate", "new.yaml", "--json").stdout)["project"] == created["project"]
        assert created["path"].endswith("/new.yaml")
        print("PASS extensionless create and YAML patch reports round-trip through undo")

        failures = [
            (yaml + "format: other\n", "invalid_yaml", "Duplicate key"),
            (yaml + '"format": other\n', "invalid_yaml", "Duplicate key"),
            (yaml.replace("format: freej-edit", "format: &name freej-edit"), "invalid_yaml", "anchors, aliases and tags"),
            (yaml.replace("format: freej-edit", "format: *name"), "invalid_yaml", "anchors, aliases and tags"),
            (yaml.replace("format: freej-edit", "format: !!str freej-edit"), "invalid_yaml", "anchors, aliases and tags"),
            (yaml + "---\nformat: other\n", "invalid_yaml", "single YAML document"),
            (yaml + "...\nformat: other\n", "invalid_yaml", "single YAML document"),
            ("".join("  " * depth + "nested:\n" for depth in range(65)) + "  " * 65 + "null\n",
             "invalid_yaml", "nesting exceeds"),
            (yaml.replace("sleid0r_wipe-left", "missing-effect"), "unavailable_effect", "stable plugin ID"),
        ]
        for content, code, diagnostic in failures:
            (work / "invalid.yaml").write_text(content)
            result = run(cli, "edit", "validate", "invalid.yaml", "--json", expected=2)
            error = json.loads(result.stdout)["error"]
            assert error["code"] == code and diagnostic in error["message"], error
        print("PASS native YAML rejects ambiguous documents and invalid projects")


if __name__ == "__main__":
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("freej", type=Path)
    parser.add_argument("--runtime", type=Path, help="use the examples from an extracted archive")
    args = parser.parse_args()
    samples = args.runtime / "examples/transitions" if args.runtime else repo / "doc/editor-demo/transitions"
    check(args.freej.resolve(), samples)
