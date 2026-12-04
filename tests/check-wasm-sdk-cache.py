#!/usr/bin/env python3
"""Verify an installed emsdk against the original locked archive contents."""

import hashlib
import os
from pathlib import Path, PurePosixPath
import sys
import tarfile


def verify(archive, directory, version=None):
    seen = set()
    with tarfile.open(archive, "r|xz") as package:
        for member in package:
            parts = PurePosixPath(member.name).parts
            if not parts or PurePosixPath(member.name).is_absolute() or ".." in parts:
                raise ValueError(f"{archive}: invalid member {member.name}")
            relative = PurePosixPath(*parts[1:])
            path = directory / relative
            if member.isdir():
                if not path.is_dir() or path.is_symlink():
                    raise ValueError(f"{path}: expected an extracted directory")
                continue
            seen.add(path)
            if member.isfile():
                if not path.is_file() or path.is_symlink():
                    raise ValueError(f"{path}: expected an extracted file")
                with package.extractfile(member) as original, path.open("rb") as installed:
                    if version and relative == PurePosixPath("emscripten/emscripten-version.txt"):
                        # The pinned emsdk installer replaces the release archive's
                        # development version line with its quoted release number.
                        same = original.read().strip() == f"{version}-git".encode() and \
                            installed.read() == f'"{version}"\n'.encode()
                    else:
                        same = hashlib.file_digest(original, "sha256").digest() == \
                            hashlib.file_digest(installed, "sha256").digest()
            elif member.issym():
                same = path.is_symlink() and os.readlink(path) == member.linkname
            else:
                raise ValueError(f"{archive}: unsupported member {member.name}")
            if not same:
                raise ValueError(f"{path}: installed file differs from {archive}")
    print(f"Verified {len(seen)} installed files and symlinks from {archive.name}")


if __name__ == "__main__":
    verify(Path(sys.argv[1]), Path(sys.argv[2]), *sys.argv[3:])
