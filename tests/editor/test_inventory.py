#!/usr/bin/env python3
"""Descriptor membership, producer parity and honest host support discovery."""
import collections
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys


def parity(rows, producer):
    actual = {row['canonical_id']: row for row in rows}
    expected = {row['id']: row for row in producer['plugins']}
    assert len(actual) == len(rows), 'duplicate runtime ID'
    assert len(expected) == len(producer['plugins']), 'duplicate producer ID'
    assert actual.keys() == expected.keys(), 'missing or unexpected descriptor'
    kinds = ['filter', 'source', 'mixer2', 'mixer3']
    assert collections.Counter(r['kind'] for r in rows) == collections.Counter(kinds[r['plugin_type']] for r in expected.values())
    for key, row in actual.items():
        fact = expected[key]
        for public, abi in [('display_name', 'name'), ('author', 'author'), ('explanation', 'explanation'),
                            ('color_model', 'color_model'), ('frei0r_version', 'frei0r_version'),
                            ('descriptor_index', 'index'), ('descriptor_version', 'descriptor_version'),
                            ('descriptor_size', 'descriptor_size')]:
            assert row[public] == fact[abi], (key, public)
        assert row['plugin_version'] == [fact['major_version'], fact['minor_version']]
        assert row['arity'] == [1, 0, 2, 3][fact['plugin_type']]
        assert row['callbacks']['update'] == fact['update']
        assert row['callbacks']['update2'] == fact['update2']
        assert len(row['parameters']) == fact['num_params']
        for control, parameter in zip(row['parameters'], fact['parameters']):
            assert control['abi_index'] == parameter['index']
            assert control['abi_type'] == parameter['type']
            assert control['display_name'] == parameter['name']
            assert control['explanation'] == parameter['explanation']


def main():
    binary = Path(sys.argv[1]).resolve()
    stage = Path(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] else None
    count = 0
    def passed(name):
        nonlocal count
        count += 1
        print('PASS', name, flush=True)
    env = dict(os.environ, HOME='/nonexistent/freej-inventory', PATH='/no-runtime-tools', SDL_VIDEODRIVER='freej-invalid-driver')
    def discover():
        run = subprocess.run([binary, 'edit', 'capabilities', '--json'], env=env, capture_output=True, timeout=30)
        assert run.returncode == 0, (run.returncode, run.stderr[-2000:])
        return json.loads(run.stdout)
    first, second = discover(), discover()
    assert first == second, 'repeated discovery changed metadata'
    assert first['executable_sha256'] == hashlib.sha256(binary.read_bytes()).hexdigest()
    passed('stable repeated discovery and actual executable identity')
    inventory = first['frei0r_inventory']
    rows = inventory['plugins']
    if inventory['bundle'] is None:
        assert rows == [] and inventory['membership'] == 'no embedded bundle'
        passed('directory provider does not claim embedded membership')
    else:
        assert stage is not None
        assert inventory['bundle']['archive_sha256'] == hashlib.sha256((stage/'lib/libfrei0r-bundle-static.a').read_bytes()).hexdigest()
        assert len({r['canonical_id'] for r in rows}) == len(rows) > 0
        legacy = {row['id']: row for row in first['effects']}
        assert {r['id'] for r in rows if r['registered']} == legacy.keys()
        for row in rows:
            assert row['id'] == 'builtin:' + row['canonical_id']
            assert row['parameters_known'] and row['parameter_count'] == len(row['parameters'])
            assert row['metadata_unavailable_reason'] is None
            assert row['callbacks']['construct'] and row['callbacks']['destruct']
            assert row['geometry']['operation'] == 'saved_filter'
            assert row['operations']['saved_filter']['requires_geometry_validation']
            assert 'requested canvas must pass construction' in row['operations']['saved_filter']['support_basis']
            if row['registered']:
                assert legacy[row['id']]['render_requires_geometry_validation']
                assert 'requested canvas must pass construction' in legacy[row['id']]['render_support_basis']
            assert row['operations']['mixer']['supported'] == (row['registered'] and row['kind'] in ['mixer2','mixer3'])
            assert 'native process_frames_at and saved sequence' in row['operations']['mixer']['support_basis']
            assert row['operations']['saved_mixer']['supported'] == (row['registered'] and
                row['kind'] in ['mixer2','mixer3'] and row['evaluation']['saved_render_eligible'])
            assert row['operations']['seek_replay']['supported'] == (row['registered'] and row['kind']!='source' and row['evaluation']['seek_replay_verified'])
            for operation, kind in [('saved_filter', 'filter'), ('live_filter', 'filter'), ('live_source', 'source')]:
                expected=(row['registered'] and row['kind'] == kind)
                if operation=='saved_filter': expected=expected and row['evaluation']['saved_render_eligible']
                assert row['operations'][operation]['supported'] == expected
                if not row['operations'][operation]['supported']:
                    assert row['operations'][operation]['failure_reason']
            for p, control in enumerate(row['parameters']):
                assert (control['id'], control['index'], control['abi_index']) == ('p'+str(p+1), p+1, p)
                assert control['default_verified'] == (control['default'] is not None)
                if not control['default_verified']:
                    assert control['default_unknown_reason']
                if control['type'] == 'string':
                    assert control['supported'] == row['registered']
                    if row['registered']: assert control['interpolation']==['hold'] and control['domain']['max_bytes']==1048576
            if row['canonical_id'] in ['brightness', 'invert0r', 'onecol0r']:
                assert row['default_geometry'] == {'width': 8, 'height': 8}
            elif row['canonical_id'] in ['colortap','delay0r']:
                assert row['default_geometry']=={'width':16,'height':16}
                assert row['parameters'][0]['default']==('esses' if row['canonical_id']=='colortap' else 0)
                if row['canonical_id']=='delay0r': assert row['evaluation']['state']=='stateful' and row['operations']['seek_replay']['supported']
            elif row['canonical_id'] in ['sleid0r_wipe-left','RGB']:
                assert row['default_geometry']=={'width':32,'height':16}
            else:
                assert row['default_geometry'] is None
        passed('all descriptors joined to unchanged host IDs with explicit operation and parameter limits')
        assert next(r for r in rows if r['canonical_id'] == 'brightness')['parameters'][0]['default'] == 0.5
        assert 'builtin:unknown-inventory-test' not in legacy
        passed('verified brightness default and unknown ID absent')
        if (stage/'plugins.json').exists():
            producer = json.loads((stage/'plugins.json').read_text())
            parity(rows, producer)
            assert set(r['kind'] for r in rows) == {'filter', 'source', 'mixer2', 'mixer3'}
            assert any(p['type'] == 'string' for r in rows for p in r['parameters'])
            assert inventory['bundle']['provenance']['source']['revision']
            rejected = {row['canonical_id']: row for row in rows if not row['registered']}
            assert {'autothresh0ld', 'colorenhance', 'pixs0r'} <= rejected.keys()
            assert all(rejected[key]['registration_failure'] == 'plugin init returned failure'
                       for key in ['autothresh0ld', 'colorenhance', 'pixs0r'])
            assert all(not op['supported'] for row in rejected.values() for op in row['operations'].values())
            for name in ['filmgrain','glitch0r','rgbnoise','cluster','gateweave','tehroxx0r','water','nervous','delaygrab','partik0l']:
                row=next(row for row in rows if row['canonical_id']==name)
                assert row['evaluation']['repeatability']=='not-reproducible'
                assert not row['operations']['saved_filter']['supported'] and not row['operations']['seek_replay']['supported']
                assert row['evaluation']['implementation_binding']['archive_sha256']==inventory['bundle']['archive_sha256']
                assert row['evaluation']['implementation_binding']['source_sha256']==inventory['bundle']['provenance']['source']['sha256']
                assert row['operations']['live_source' if row['kind']=='source' else 'live_filter']['supported']
            ntsc=next(row for row in rows if row['canonical_id']=='ntsc')
            assert ntsc['evaluation']['repeatability']=='unverified' and ntsc['operations']['saved_filter']['supported']
            passed('complete producer parity including typed strings native mixers and reproducibility limits')
            mutations = [rows + [rows[0]], rows[1:], copy.deepcopy(rows)]
            mutations[-1][0]['author'] += ' drift'
            for changed in mutations:
                try:
                    parity(changed, producer)
                except AssertionError:
                    continue
                raise AssertionError('parity accepted duplicate, missing ID or metadata drift')
            passed('duplicate missing and silently changed metadata rejected')
        else:
            assert all(row['evaluation']['implementation_binding'] is None and
                       row['evaluation']['repeatability']=='unverified' and
                       not row['operations']['seek_replay']['supported'] for row in rows)
            passed('same-ID nonportable BUNDLE does not inherit pinned implementation classifications')
        if len(sys.argv) > 3:
            # The production smoke supplies a known-good 16x16 media project.
            # Probe colortap's owned string validation at its verified geometry.
            project = Path(sys.argv[3]).resolve()
            doc = json.loads(project.read_text())
            request = project.parent/'inventory-request.json'
            by_kind = {row['kind']: row['id'] for row in rows if row['registered']}
            string_filter = next(row for row in rows if row['canonical_id'] == 'colortap')
            string_id = next(p['id'] for p in string_filter['parameters'] if p['type'] == 'string')
            cases = [('builtin:unknown-inventory-test', {}, 'unavailable_effect')]
            cases += [(by_kind[kind], {}, 'unavailable_capability') for kind in ['source', 'mixer2', 'mixer3']]
            cases += [(string_filter['id'], {string_id: {'value': 'test', 'interpolation': 'linear', 'keys': []}}, 'invalid_request')]
            cases += [('builtin:'+name, {}, 'unavailable_capability') for name in ['filmgrain','glitch0r','rgbnoise']]
            for plugin, params, error in cases:
                doc['effects'] = [{'id': 'probe', 'plugin': plugin, 'parameters': params, 'bypass': False}]
                request.write_text(json.dumps(doc))
                result = subprocess.run([binary, 'edit', 'validate', request, '--json'], env=env, capture_output=True, timeout=30)
                answer = json.loads(result.stdout)
                assert result.returncode != 0 and answer['error']['code'] == error, (plugin, answer)
            passed('shipping CLI rejects unknown ID source saved mixers string interpolation and known nonreproducible filters')
            # Colortap is deliberately unconstructed during discovery. Its
            # constructor only stores dimensions and allocates its string table.
            # Eligibility must still validate the requested canvas before use.
            assert string_filter['default_geometry'] == {'width':16,'height':16}
            assert legacy[string_filter['id']]['render_supported']
            doc['effects'] = [{'id': 'probe', 'plugin': string_filter['id'], 'parameters': {
                string_id: {'value': 'sepia', 'interpolation':'hold', 'keys':[]}}, 'bypass': False}]
            for width, expected in [(16, None), (17, 'unavailable_capability')]:
                doc['canvas']['width'] = width
                request.write_text(json.dumps(doc))
                result = subprocess.run([binary, 'edit', 'validate', request, '--json'], env=env, capture_output=True, timeout=30)
                answer = json.loads(result.stdout)
                if expected is None:
                    assert result.returncode == 0 and answer['ok'], answer
                else:
                    assert result.returncode != 0 and answer['error']['code'] == expected, answer
                    assert 'canvas must be 8..2048 and a multiple of 8' in answer['error']['message']
            passed('structural filter eligibility preserves requested-geometry construction and errors')
    print(f'{count} inventory checks passed')


if __name__ == '__main__':
    main()
