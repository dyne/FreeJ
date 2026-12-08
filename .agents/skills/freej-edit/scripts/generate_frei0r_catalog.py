#!/usr/bin/env python3
"""Generate the installed catalog from this executable's capabilities.

Use --binary /path/to/freej, or --capabilities a saved capabilities response.
Pass the matching producer plugins.json with --producer when available.
The output contains the compact index, full reference and machine inventory.
No plugin is invoked beyond the executable's own capability discovery.
During installation, --identity-binary binds results from the matching build
executable to installed bytes after RPATH rewriting.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

GROUPS = ['Transitions', 'Blend and compositing mixers', 'Correction', 'Stylization',
          'Key and matte', 'Temporal effects', 'Generators', 'Uncategorized filter',
          'Uncategorized source', 'Uncategorized mixer2', 'Uncategorized mixer3', 'Uncategorized unknown']
OUTPUTS = ['frei0r-index.md', 'frei0r-reference.md', 'frei0r-inventory.json']


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, indent=2) + '\n'


def cell(value):
    return (str('unknown' if value is None else value).replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')
            .replace('[', '&#91;').replace(']', '&#93;').replace('\\', '\\\\').replace('|', '\\|')
            .replace('\r', ' ').replace('\n', ' ').replace('`', "'"))


def anchor(identifier):
    return re.sub(r'[^\w -]', '', identifier.lower()).replace(' ', '-')


def validate(capabilities, producer, tags):
    if not capabilities.get('ok'):
        raise ValueError('capabilities response failed')
    inventory = capabilities['frei0r_inventory']
    rows = inventory['plugins']
    ids = [row['canonical_id'] for row in rows]
    manifest = (inventory['bundle'] or {}).get('manifest') or {}
    if 'plugin_count' in manifest and manifest['plugin_count'] != len(rows):
        raise ValueError('embedded membership drift: count differs from bundle manifest')
    if len(set(ids)) != len(ids):
        raise ValueError('duplicate embedded ID')
    if len({anchor(row['id']) for row in rows}) != len(rows):
        raise ValueError('duplicate reference anchor')
    legacy = {row['id']: row for row in capabilities['effects']}
    if inventory['bundle'] is not None and {row['id'] for row in rows if row['registered']} != legacy.keys():
        raise ValueError('embedded/host membership drift')
    for row in rows:
        if row['id'] != 'builtin:' + row['canonical_id']:
            raise ValueError('canonical/host ID mismatch: ' + row['canonical_id'])
        if row['registered'] != (row['id'] in legacy):
            raise ValueError('registration/host membership mismatch: ' + row['canonical_id'])
        for index, control in enumerate(row['parameters']):
            if (control['id'], control['abi_index'], control['index']) != ('p'+str(index+1), index, index+1):
                raise ValueError('ABI/pN mapping mismatch: ' + row['canonical_id'])
        if row['registered']:
            if [p['id'] for p in row['parameters']] != [p['id'] for p in legacy[row['id']]['parameters']]:
                raise ValueError('host control mismatch: ' + row['canonical_id'])
            for control, host_control in zip(row['parameters'], legacy[row['id']]['parameters']):
                for key in ['type', 'supported', 'interpolation', 'domain', 'default']:
                    if control[key] != host_control[key]:
                        raise ValueError('host control support drift: ' + row['canonical_id'] + '/' + control['id'] + '/' + key)
            if row['operations']['saved_filter']['supported'] != legacy[row['id']]['render_supported']:
                raise ValueError('saved filter support drift: ' + row['canonical_id'])
            if row['operations']['mixer']['supported'] != (row['kind'] in ['mixer2', 'mixer3']):
                raise ValueError('native mixer support drift: ' + row['canonical_id'])
    if producer is not None:
        expected = {row['id']: row for row in producer['plugins']}
        if len(expected) != len(producer['plugins']):
            raise ValueError('duplicate producer ID')
        if set(ids) != expected.keys():
            raise ValueError('producer/runtime membership drift; missing=' + repr(sorted(expected.keys()-set(ids))) +
                             ' unexpected=' + repr(sorted(set(ids)-expected.keys())))
        for row in rows:
            fact = expected[row['canonical_id']]
            for public, abi in [('display_name', 'name'), ('author', 'author'), ('explanation', 'explanation'), ('color_model', 'color_model'),
                                ('descriptor_index', 'index'), ('descriptor_version', 'descriptor_version'), ('descriptor_size', 'descriptor_size'),
                                ('frei0r_version', 'frei0r_version')]:
                if row[public] != fact[abi]:
                    raise ValueError('producer metadata drift: ' + row['canonical_id'] + '/' + public)
            if row['kind'] != ['filter', 'source', 'mixer2', 'mixer3'][fact['plugin_type']] or len(row['parameters']) != fact['num_params']:
                raise ValueError('producer kind/control count drift: ' + row['canonical_id'])
            if row['plugin_version'] != [fact['major_version'], fact['minor_version']] or row['arity'] != [1, 0, 2, 3][fact['plugin_type']]:
                raise ValueError('producer version/arity drift: ' + row['canonical_id'])
            if row['callbacks']['update'] != fact['update'] or row['callbacks']['update2'] != fact['update2']:
                raise ValueError('producer callback drift: ' + row['canonical_id'])
            for control, fact_control in zip(row['parameters'], fact['parameters']):
                if (control['abi_index'], control['abi_type'], control['display_name'], control['explanation']) != (
                        fact_control['index'], fact_control['type'], fact_control['name'], fact_control['explanation']):
                    raise ValueError('producer control metadata drift: ' + row['canonical_id'])
    authored = {}
    for group, members in tags['groups'].items():
        if group not in GROUPS:
            raise ValueError('unknown use group: ' + group)
        for identifier in members:
            if identifier in authored:
                raise ValueError('duplicate authored use tag: ' + identifier)
            authored[identifier] = {'group': group}
    if producer is not None and set(authored)-set(ids):
        raise ValueError('authored ID missing from embedded inventory: ' + repr(sorted(set(authored)-set(ids))))
    by_id = {row['canonical_id']: row for row in rows}
    for identifier, tag in authored.items():
        if identifier in by_id and tag['group'] == 'Transitions':
            row = by_id[identifier]
            if row['kind'] == 'unknown':
                continue  # An authored alias cannot establish unavailable ABI facts.
            progress = tags['transition_progress']
            if row['kind'] != 'mixer2' or not any(p['id'] == progress and p['type'] == 'number' for p in row['parameters']):
                raise ValueError('transition control drift: ' + identifier + '/' + progress)
            tag['progress_control'] = progress
    return inventory, {key: value for key, value in authored.items() if key in by_id and by_id[key]['kind'] != 'unknown'}


def omission_lines(bundle):
    omissions = (bundle or {}).get('omissions')
    if omissions is None:
        return ['Omission reasons are unavailable for this build; no external plugin directory is inferred.']
    return [f'- `{cell(identifier)}`: {cell(reason)}.' for reason, members in sorted(omissions.items()) for identifier in sorted(members)]


def generate(capabilities, producer, tags):
    inventory, authored = validate(capabilities, producer, tags)
    identity = {key: capabilities[key] for key in ['profile', 'host_version', 'executable_sha256']}
    machine = {'schema_version': 1, 'build': identity, 'abi_inventory': inventory,
               'authored_use_tags': authored,
               'use_tags_sha256': hashlib.sha256(canonical(tags).encode()).hexdigest()}
    groups = {name: [] for name in GROUPS}
    for row in sorted(inventory['plugins'], key=lambda row: row['canonical_id']):
        tag = authored.get(row['canonical_id'])
        group = tag['group'] if tag else ('Blend and compositing mixers' if row['kind'] in ['mixer2', 'mixer3'] else
                                        'Generators' if row['kind'] == 'source' else 'Uncategorized ' + row['kind'])
        groups[group].append(row)
    bundle = inventory['bundle']
    revision = ((bundle or {}).get('provenance') or {}).get('source', {}).get('revision', 'unknown')
    preface = [f"Executable SHA-256: `{identity['executable_sha256']}`. Profile: `{identity['profile']}`. Bundle revision: `{revision}`.",
        '', 'Membership and execution support are separate. The native frame adapter executes filters and ordered two/three-input mixers. Sources retain the generator path. Use per-plugin operation flags to select saved transitions/composites and JavaScript Picture operations; registered membership alone does not establish a supported context.',
        'Registered typed controls include owned strings. Boolean, string, color and position keys use hold; doubles can interpolate. Per-plugin operation flags and control limits below are authoritative.',
        'Filter support is structural: validate a saved project at its requested canvas before rendering. Discovery probes defaults only at explicitly verified geometry; unknown defaults are not zero.',
        'Seeking reconstructs the instance and replays inputs and automated controls from frame zero at the same output cadence. Reset preserves cached controls; unknown state/determinism remains unverified. Known process-global or wall-clock randomness cannot be reproduced by instance reset.',
        '', 'Browsing categories and progress aliases are authored use tags. Names, inputs, controls, callbacks, defaults and support flags come from the executable ABI inventory. A progress alias does not define endpoint or direction behavior.', '']
    index = ['# Embedded frei0r index', '', *preface,
        '[Detailed reference](frei0r-reference.md) · [Machine inventory](frei0r-inventory.json)', '',
        'Regenerate offline with the shipped helper (Python 3 required):', '', '```sh',
        'python3 "$SKILL/scripts/generate_frei0r_catalog.py" --binary /path/to/bin/freej --output catalog', '```',
        '', 'For a saved capabilities response, use `--capabilities FILE`; add `--producer plugins.json` to require producer parity. The helper uses the adjacent authored `frei0r-use-tags.json` by default.', '']
    detail = ['# Embedded frei0r reference', '', *preface, '[Compact index](frei0r-index.md) · [Machine inventory](frei0r-inventory.json)', '']
    for group, rows in groups.items():
        if not rows:
            continue
        index += ['## ' + group, '', '| Plugin | Inputs | Controls | Current host support |', '| --- | --- | --- | --- |']
        for row in rows:
            supported = ', '.join(name for name, op in row['operations'].items() if op['supported']) or 'none'
            parameters_known = row.get('parameters_known', row['kind'] != 'unknown')
            controls = ', '.join(p['id'] + ':' + p['type'] for p in row['parameters']) or ('none' if parameters_known else 'unknown')
            display_name = row.get('display_name') or row['canonical_id']
            index.append(f"| [{cell(display_name)}](frei0r-reference.md#{anchor(row['id'])}) (`{cell(row['id'])}`) | {cell(row['arity'])} ({row['kind']}) | {controls} | {supported} |")
            detail += ["## " + row['id'], '', f"**{cell(display_name)}** — {cell(row.get('explanation'))}", '',
                f"Author: {cell(row.get('author'))}. Kind: `{row['kind']}`. Ordered inputs: {cell(row['arity'])}. Color model: `{cell(row.get('color_model'))}` (0 BGRA8888, 1 RGBA8888, 2 PACKED32).",
                f"Canonical ID: `{row['canonical_id']}`. Descriptor index: {row['descriptor_index']}. Metadata source: `{row['metadata_source']}`.",
                f"Registered: {'yes' if row['registered'] else 'no: ' + cell(row['registration_failure'])}.", '']
            if row.get('metadata_unavailable_reason'):
                detail += ['Metadata unavailable: ' + cell(row['metadata_unavailable_reason']) + '.', '']
            evaluation = row.get('evaluation')
            if evaluation:
                detail += [f"Evaluation state: `{evaluation['state']}`. Repeatability: `{evaluation['repeatability']}`.",
                           cell(evaluation['reset']) + '.', cell(evaluation['seek']) + '.',
                           'Limitation: ' + cell(evaluation['limitation']) + '.' if evaluation['limitation'] else
                           'Verified repeatability applies to this pinned implementation and the tested controls and geometry.', '']
                binding=evaluation.get('implementation_binding')
                if binding:
                    detail += [f"Classification bound to source `{binding['source_revision']}` (archive SHA-256 `{binding['source_sha256']}`), "
                               f"target `{binding['target']}`, profile `{binding['profile']}`, and embedded library SHA-256 `{binding['archive_sha256']}`.", '']
                else:
                    detail += ['No reviewed portable implementation binding; matching IDs do not establish repeatability.', '']
            if row['canonical_id'] in authored:
                tag = authored[row['canonical_id']]
                detail += [f"Authored use tag: {tag['group']}." + (f" Progress alias: `{tag['progress_control']}`; endpoint behavior is not verified here." if 'progress_control' in tag else ''), '']
            detail += ['| Operation | Eligible | Limitation |', '| --- | --- | --- |']
            for name, op in sorted(row['operations'].items()):
                reason = op['failure_reason'] or op.get('support_basis') or 'construct and validate at the requested geometry'
                detail.append(f"| `{name}` | {'yes' if op['supported'] else 'no'} | {cell(reason)} |")
            geometry = row.get('default_geometry')
            detail += ['', 'Verified discovery geometry: ' + (f"{geometry['width']}×{geometry['height']}." if geometry else 'unknown; not constructed during discovery.'),
                'Saved-filter canvas constraint: 8..2048 per dimension, multiples of 8. This does not certify every plugin at every permitted canvas.',
                'Callbacks available: ' + ', '.join(f'`{name}`' for name, available in sorted(row['callbacks'].items()) if available) + '.', '',
                '| Control | ABI index | Name and explanation | Type | Default | Host control |', '| --- | --- | --- | --- | --- | --- |']
            for control in row['parameters']:
                default = json.dumps(control['default'], ensure_ascii=False) if control['default_verified'] else 'unknown: ' + control['default_unknown_reason']
                support = 'supported' if control['supported'] else 'unavailable: ' + control['unavailable_reason']
                detail.append(f"| `{control['id']}` | {control['abi_index']} | {cell(control['display_name'])}: {cell(control['explanation'])} | {control['type']} | {cell(default)} | {cell(support)} |")
            if not row['parameters']:
                detail.append('| none | — | No controls | — | — | — |' if parameters_known else
                              '| unknown | — | Parameter metadata unavailable | unknown | unknown | unavailable |')
            detail.append('')
        index.append('')
    for document in [index, detail]:
        document += ['## Omitted from the portable bundle', '', *omission_lines(bundle), '']
    if not inventory['plugins']:
        index += ['This executable has no embedded bundle. Use its live `effects` response for directory-provider registrations; no directory listing is treated as embedded membership.', '']
    return dict(zip(OUTPUTS, ['\n'.join(index), '\n'.join(detail), canonical(machine)]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument('--binary', type=Path)
    inputs.add_argument('--capabilities', type=Path)
    parser.add_argument('--identity-binary', type=Path, help='matching installed executable whose hash replaces the build executable identity')
    parser.add_argument('--producer', default='')
    parser.add_argument('--tags', type=Path, default=Path(__file__).with_name('frei0r-use-tags.json'))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.binary:
        run = subprocess.run([args.binary.resolve(), 'edit', 'capabilities', '--json'], capture_output=True, timeout=60)
        if run.returncode:
            raise ValueError('capability discovery failed: ' + (run.stdout + run.stderr).decode(errors='replace')[-2000:])
        capabilities = json.loads(run.stdout)
    else:
        capabilities = json.loads(args.capabilities.read_text())
    if args.identity_binary:
        capabilities['executable_sha256'] = hashlib.sha256(args.identity_binary.read_bytes()).hexdigest()
    producer = json.loads(Path(args.producer).read_text()) if args.producer else None
    outputs = generate(capabilities, producer, json.loads(args.tags.read_text()))
    args.output.mkdir(parents=True, exist_ok=True)
    for name, content in outputs.items():
        (args.output/name).write_text(content, encoding='utf-8')
    print(f"frei0r catalog: {len(capabilities['frei0r_inventory']['plugins'])} entries; {len(outputs)} generated files")


if __name__ == '__main__':
    try:
        main()
    except (ValueError, KeyError, TypeError) as error:
        sys.exit('catalog error: ' + str(error))
