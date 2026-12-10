#!/usr/bin/env python3
"""Package, verify and retrieve the pinned SpiderMonkey WASI Preview 1 SDK."""

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import tarfile
import tempfile

from mozjs_sdk import ENGINE_LOCK, REPO, TESTS, input_rows, materialize_notices, source_pin, stage_files

PUBLISHER = "dyne/freej"
WORKFLOW = ".github/workflows/mozjs-wasi-sdk.yml"
TARGET = "wasm32-wasip1"
WASI_LOCK = TESTS / "mozjs-probe/wasi.lock"
ASSET = "mozjs-sdk-wasm32-wasip1.tar.xz"
RECIPES = (
    "tests/mozjs-inputs.sh", "tests/mozjs_sdk.py", "tests/mozjs-wasi-build.sh",
    "tests/mozjs-wasi-smoke.sh", "tests/mozjs_wasi_sdk.py",
    "tests/show-replay/wasi-js-probe.cpp", "tests/native-ci.lock", "tests/wasi-graphics.lock",
    "tests/wasi-graphics-build.sh", "tests/wasi-graphics-patches.py",
    "tests/show-replay/wasi-vector-probe.cpp", "tests/show-replay/liquid-emblem-live.js",
    "tests/show-replay/liquid-emblem-wasi.js", "src/vector_painter.cpp", "src/vector_painter.h",
    "src/geo_path.cpp", "src/include/geo_path.h", "src/rgba_pixels.h", WORKFLOW,
)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def identity():
    evidence = {
        "engine": input_rows(ENGINE_LOCK.read_text()),
        "target": input_rows(WASI_LOCK.read_text()),
        "recipes": {path: digest(REPO / path) for path in RECIPES},
    }
    checksum = hashlib.sha256(json.dumps(evidence, sort_keys=True).encode()).hexdigest()
    return f"mozjs-wasi-sdk-{source_pin(ENGINE_LOCK.read_text())[2]}-{checksum}"


def version_and_name():
    version = source_pin(ENGINE_LOCK.read_text())[2]
    return version, f"mozjs-{version.split('.')[0]}"


def validate(stage):
    version, name = version_and_name()
    files = stage_files(stage)
    required = (
        "bin/js.wasm", f"include/{name}/jsapi.h", f"lib/lib{name}-wasi.a",
        f"share/{name}/config.status.json", f"share/{name}/engine.lock",
        f"share/{name}/wasi.lock", "share/licenses/mozjs/LICENSE",
        "share/licenses/mozjs/licenses.json", "share/licenses/mozjs/sourcestamp.txt",
    )
    if any(path not in files for path in required):
        raise ValueError("incomplete SpiderMonkey WASI SDK")
    config = json.loads((stage / f"share/{name}/config.status.json").read_text())["substs"]
    if (config["MOZILLA_VERSION"], config["TARGET_OS"], config["RUST_TARGET"], config["JS_STANDALONE"]) != (
        version, "WASI", TARGET, "1"
    ):
        raise ValueError("unexpected SpiderMonkey WASI build configuration")
    source_stamp = re.search(r"(?m)^# Release archive sourcestamp: ([0-9a-f]{40})\b", ENGINE_LOCK.read_text())
    actual_stamp = (stage / "share/licenses/mozjs/sourcestamp.txt").read_text().splitlines()[-1].rsplit("/", 1)[-1]
    if not source_stamp or actual_stamp != source_stamp[1]:
        raise ValueError("unexpected SpiderMonkey source stamp")
    for lock in (ENGINE_LOCK, WASI_LOCK):
        if (stage / f"share/{name}" / lock.name).read_bytes() != lock.read_bytes():
            raise ValueError(f"mismatched SDK input lock: {lock.name}")
    with (stage / "bin/js.wasm").open("rb") as command:
        if command.read(8) != b"\0asm\1\0\0\0":
            raise ValueError("expected a core WebAssembly command")
    return {"version": 1, "input": identity(), "target": TARGET, "files": files}


def pack(source, obj, sdk, stage, archive):
    _, name = version_and_name()
    stage.mkdir()
    (stage / "bin").mkdir()
    (stage / "lib").mkdir()
    shutil.copyfile(obj / "dist/bin/js", stage / "bin/js.wasm")
    shutil.copytree(obj / "dist/include", stage / f"include/{name}")
    metadata = stage / f"share/{name}"
    metadata.mkdir(parents=True)
    for path in (ENGINE_LOCK, WASI_LOCK, obj / "config.status.json"):
        shutil.copyfile(path, metadata / path.name)
    materialize_notices(source, obj, stage)

    # Mozilla's shell link list identifies support objects without shell code.
    objects = []
    for path in (obj / "js/src/shell/js.list").read_text().splitlines():
        if not path.startswith("../../../"):
            continue
        member = PurePosixPath(path.removeprefix("../../../"))
        if member.is_absolute() or ".." in member.parts or member.suffix != ".o":
            raise ValueError(f"unexpected SpiderMonkey link member: {path}")
        objects.append(member)
    if not objects or any(not (obj / member).is_file() for member in objects):
        raise ValueError("missing SpiderMonkey link objects")
    archive_path = stage / f"lib/lib{name}-wasi.a"
    recipe = [
        f"create {archive_path}",
        "addlib js/src/build/libjs_static.a",
        *(f"addmod {member}" for member in objects),
        f"addlib {TARGET}/release/libjsrust.a",
        "addlib build/pure_virtual/libpure_virtual.a",
        "save",
        "end",
    ]
    subprocess.run([sdk / "bin/llvm-ar", "-M"], input="\n".join(recipe) + "\n",
                   text=True, cwd=obj, check=True)
    manifest = validate(stage)
    (stage / "sdk-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    with tarfile.open(archive, "x:xz", preset=3) as bundle:
        bundle.add(stage, arcname="stage")


def unpack(archive, destination):
    if destination.exists():
        raise ValueError(f"SDK destination already exists: {destination}")
    with tempfile.TemporaryDirectory(prefix="mozjs-wasi-unpack-", dir=destination.parent) as scratch:
        root = Path(scratch)
        with tarfile.open(archive, "r:xz") as bundle:
            members = bundle.getmembers()
            names = set()
            for item in members:
                path = PurePosixPath(item.name)
                if (not path.parts or path.parts[0] != "stage" or ".." in path.parts
                        or not (item.isfile() or item.isdir()) or path in names):
                    raise ValueError(f"invalid SDK archive member: {item.name}")
                names.add(path)
            bundle.extractall(root, members, filter="data")
        stage = root / "stage"
        manifest = json.loads((stage / "sdk-manifest.json").read_text())
        if validate(stage) != manifest:
            raise ValueError("WASI SDK manifest does not match the extracted files")
        stage.rename(destination)


def fetch(destination):
    with tempfile.TemporaryDirectory(prefix="mozjs-wasi-fetch-") as scratch:
        subprocess.run(["gh", "release", "download", identity(), "--repo", PUBLISHER,
                        "--pattern", ASSET, "--dir", scratch], check=True)
        archive = Path(scratch) / ASSET
        subprocess.run(["gh", "attestation", "verify", archive, "--repo", PUBLISHER,
                        "--signer-workflow", f"{PUBLISHER}/{WORKFLOW}",
                        "--source-ref", "refs/heads/master"], check=True)
        unpack(archive, destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("identity")
    for command, paths in (("pack", ("source", "obj", "sdk", "stage", "archive")),
                           ("unpack", ("archive", "destination")), ("fetch", ("destination",))):
        sub = commands.add_parser(command)
        for path in paths:
            sub.add_argument(path, type=Path)
        sub.set_defaults(paths=paths)
    args = parser.parse_args()
    if args.command == "identity":
        print(identity())
    else:
        {"pack": pack, "unpack": unpack, "fetch": fetch}[args.command](
            *(getattr(args, path).resolve() for path in args.paths)
        )
