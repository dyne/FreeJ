"""Attribute the portable registry and representative plugin members to one archive."""
from pathlib import Path
import io
import re


def inspect_bundle_map(text, archive, sdk_archive):
    archive, sdk_archive = Path(archive).resolve(), Path(sdk_archive).resolve()
    assert str(archive) != str(sdk_archive), 'the portable stage must be separate from the SDK'
    found = {}
    paths = {}
    for line_number, line in enumerate(io.StringIO(text), 1):
        if '.a(' not in line:
            continue
        for match in re.finditer(r'(/[^\s()]+\.a)\(([^()\n]+)\)', line):
            raw = match[1]
            if raw not in paths:
                paths[raw] = Path(raw).resolve()
            candidate = paths[raw]
            assert candidate != sdk_archive, 'SDK frei0r member linked'
            if candidate == archive:
                found.setdefault(match[2], line_number)
    required = ['frei0r-bundle-registry.c.o', 'brightness.c.o', 'cairoblend.c.o', 'alphaover.cpp.o']
    assert all(member in found for member in required), 'missing staged registry/plugin member attribution'
    return {member: found[member] for member in required}
