"""Call the installed FreeJ editor from Python with its native JSON contract."""
import json
import os
import subprocess


class EditError(RuntimeError):
    def __init__(self, report, returncode):
        self.report = report
        self.returncode = returncode
        error = report["error"]
        super().__init__(f"{error['code']} {error['field']}: {error['message']}")


def edit(command, *arguments, binary=None, cwd=None):
    """Return one JSON report. Paths are passed literally, including spaces."""
    argv = [binary or os.environ.get("FREEJ_BIN", "freej"), "edit", command,
            *map(str, arguments), "--json"]
    result = subprocess.run(argv, cwd=cwd, capture_output=True)
    try:
        report = json.loads(result.stdout)
    except (ValueError, UnicodeError) as exc:
        raise RuntimeError(f"FreeJ {command} exited {result.returncode}: "
                           f"{result.stderr.decode(errors='replace')[-2000:]}") from exc
    if not report["ok"]:
        raise EditError(report, result.returncode)
    result.check_returncode()
    return report
