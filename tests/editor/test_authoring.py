"""Check the editing CLI for people and the optional YAML import tool."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def check(cli, samples, importer):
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
        assert positions == sorted(positions) and "import_yaml.py" in help_text

        plain = run(cli, "edit", "validate", "join.json", "--preset", "reference")
        assert plain.stdout == 'Valid project "two-shot-wipe" (revision 1) for the reference preset.\n'
        original = json.loads((work / "join.json").read_text())
        report = json.loads(run(cli, "edit", "validate", "join.json", "--json").stdout)
        assert report["project"] == original
        invalid = run(cli, "edit", "validate", "unknown-plugin.json", expected=2)
        transition = json.loads((work / "unknown-plugin.json").read_text())["transitions"][0]["id"]
        assert not invalid.stdout
        assert f'"{transition}" at /transitions/0/plugin' in invalid.stderr
        assert "freej edit capabilities --json" in invalid.stderr
        error = json.loads(run(cli, "edit", "validate", "unknown-plugin.json", "--json", expected=2).stdout)
        assert error == {"ok": False, "error": {"code": "unavailable_effect", "field": "/transitions/0/plugin",
                                               "message": "stable plugin ID is not installed"}}
        (work / "broken.json").write_text('{"clips": [}')
        assert "Check commas, brackets and quotes" in run(
            cli, "edit", "validate", "broken.json", expected=2).stderr
        print("PASS grouped help, text validation and existing JSON diagnostics")

        def convert(source, output, expected=0):
            return run(sys.executable, "-B", importer, source, "-o", output, "--freej", cli, expected=expected)

        output = work / "imported edit.json"
        convert("join.yaml", output.name)
        assert json.loads(output.read_text()) == original
        converted_report = json.loads(run(cli, "edit", "validate", output.name, "--json").stdout)
        assert converted_report["project"] == original
        before = output.read_bytes()
        assert "already exists" in convert("join.yaml", output.name, expected=1).stderr
        assert output.read_bytes() == before
        (work / "other").mkdir()
        assert "beside the YAML project" in convert("join.yaml", "other/edit.json", expected=1).stderr
        assert not (work / "other/edit.json").exists()

        yaml = (work / "join.yaml").read_text()
        (work / "new id.yaml").write_text(yaml.replace("id: two-shot-wipe", "id: on"))
        convert("new id.yaml", "new id.json")
        assert json.loads((work / "new id.json").read_text())["id"] == "on"
        failures = [
            ("format: one\nformat: two\n", "Duplicate key"),
            ("format: &name freej-edit\n", "anchors, aliases and tags"),
            ("format: !!str freej-edit\n", "anchors, aliases and tags"),
            ("format: one\n---\nformat: two\n", "single document"),
            ("value: " + "[" * 65 + "null" + "]" * 65, "nesting exceeds"),
            (yaml.replace("path: A.mov", "path: missing.mov"), "missing"),
            (yaml.replace("sleid0r_wipe-left", "missing-effect"), "unavailable_effect /transitions/0/plugin"),
        ]
        for content, diagnostic in failures:
            (work / "invalid.yaml").write_text(content)
            result = convert("invalid.yaml", "invalid.json", expected=1)
            assert diagnostic in result.stderr, result.stderr
            assert not (work / "invalid.json").exists()
            assert not list(work.glob(".freej-yaml-*"))
        print("PASS YAML parity, literal string, no overwrite and rejected inputs")


if __name__ == "__main__":
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("freej", type=Path)
    parser.add_argument("--runtime", type=Path, help="use the examples and importer from an extracted archive")
    args = parser.parse_args()
    samples = args.runtime / "examples/transitions" if args.runtime else repo / "doc/editor-demo/transitions"
    importer = (args.runtime or repo) / ".agents/skills/freej-edit/scripts/import_yaml.py"
    check(args.freej.resolve(), samples, importer.resolve())
