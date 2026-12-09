"""Convert one YAML project to JSON and validate it with FreeJ before saving."""
import argparse
import json
import os
from pathlib import Path
import re
import tempfile

from freej_edit import edit


MAX_PROJECT_BYTES = 4 * 1024 * 1024
JSON_NUMBER = re.compile(r"-?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?")


def read_yaml(source):
    try:
        import yaml
    except ModuleNotFoundError as error:
        raise RuntimeError("YAML import requires PyYAML. Install it in the Python environment running this command.") from error

    class ProjectLoader(yaml.BaseLoader):
        depth = 0

        def compose_node(self, parent, index):
            event = self.peek_event()
            if event.anchor or event.tag:
                raise yaml.MarkedYAMLError(
                    problem="Project YAML uses plain data. Expand anchors, aliases and tags.",
                    problem_mark=event.start_mark,
                )
            if self.depth >= 64:
                raise ValueError("YAML nesting exceeds 64 levels.")
            self.depth += 1
            try:
                return super().compose_node(parent, index)
            finally:
                self.depth -= 1

        def construct_scalar(self, node):
            value = super().construct_scalar(node)
            if node.style is None:
                if value == "":
                    return None
                if value in ("true", "false", "null") or JSON_NUMBER.fullmatch(value):
                    return json.loads(value)
            return value

        def construct_mapping(self, node, deep=False):
            result = {}
            for key_node, value_node in node.value:
                key = self.construct_object(key_node, deep=deep)
                if not isinstance(key, str) or key == "<<":
                    raise yaml.MarkedYAMLError(
                        problem="Use text keys and write out merged values.",
                        problem_mark=key_node.start_mark,
                    )
                if key in result:
                    raise yaml.MarkedYAMLError(
                        problem=f"Duplicate key {key!r}.",
                        problem_mark=key_node.start_mark,
                    )
                result[key] = self.construct_object(value_node, deep=deep)
            return result

    with source.open("rb") as stream:
        data = stream.read(MAX_PROJECT_BYTES + 1)
    if len(data) > MAX_PROJECT_BYTES:
        raise ValueError("YAML project exceeds 4 MiB.")
    try:
        project = yaml.load(data.decode("utf-8-sig"), Loader=ProjectLoader)
    except yaml.YAMLError as error:
        raise ValueError(str(error)) from error
    if not isinstance(project, dict):
        raise ValueError("A YAML project must be a mapping of fields to values.")
    return project


def import_project(source, output, binary):
    directory = source.parent.resolve()
    if output.parent.resolve() != directory or output.suffix.lower() != ".json":
        raise ValueError("Choose a new .json file beside the YAML project so media paths still point to the same files.")
    project = read_yaml(source)
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", prefix=".freej-yaml-",
                                     suffix=".json", dir=directory) as candidate:
        json.dump(project, candidate, allow_nan=False, ensure_ascii=False, indent=2)
        candidate.write("\n")
        candidate.flush()
        edit("validate", candidate.name, binary=binary)
        try:
            os.link(candidate.name, output)
        except FileExistsError as error:
            raise ValueError(f"{output} already exists. Choose a new output file.") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="YAML project file")
    parser.add_argument("-o", "--output", required=True, type=Path, help="new .json file beside the YAML project")
    parser.add_argument("--freej", help="FreeJ executable (defaults to FREEJ_BIN or freej on PATH)")
    args = parser.parse_args()
    try:
        import_project(args.source, args.output, args.freej)
    except (ValueError, OSError, RuntimeError) as error:
        parser.exit(1, f"{args.source}: {error}\n")
    print(f"Saved validated project to {args.output}")


if __name__ == "__main__":
    main()
