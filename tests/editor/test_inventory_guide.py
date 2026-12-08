#!/usr/bin/env python3
"""Deterministic generated catalog, exact ABI references, drift and installation."""
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
repo = Path(__file__).resolve().parents[2]
scripts = repo/'.agents/skills/freej-edit/scripts'
generator = scripts/'generate_frei0r_catalog.py'
build = Path(sys.argv[1]).resolve()
stage = Path(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] else None
binary = build/'src/freej'
producer = stage/'plugins.json' if stage and (stage/'plugins.json').exists() else None
evidence = build/'tests/edit-inventory-guide-evidence'
evidence.mkdir(parents=True, exist_ok=True)
env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
count = 0
command_count = 0


def passed(name):
    global count
    count += 1
    print('PASS', name, flush=True)


def run(command, success=True):
    global command_count
    command_count += 1
    result = subprocess.run(list(map(str, command)), env=env, capture_output=True, timeout=120)
    (evidence/f'{command_count:02d}.stdout').write_bytes(result.stdout)
    (evidence/f'{command_count:02d}.stderr').write_bytes(result.stderr)
    assert (result.returncode == 0) == success, (command, result.returncode, result.stdout[-2000:], result.stderr[-2000:])
    return result


def contents(directory):
    return {path.name: path.read_bytes() for path in directory.iterdir() if path.is_file()}


def main():
    capabilities = json.loads(run([binary, 'edit', 'capabilities', '--json']).stdout)
    rows = capabilities['frei0r_inventory']['plugins']
    with tempfile.TemporaryDirectory(prefix='catalog-', dir=evidence) as temporary:
        root = Path(temporary)
        first, second = root/'first', root/'second'
        command = [sys.executable, generator, '--binary', binary]
        if producer:
            command += ['--producer', producer]
        for output in [first, second]:
            run(command + ['--output', output])
        generated = contents(first)
        assert generated == contents(second)
        assert set(generated) == {'frei0r-index.md', 'frei0r-reference.md', 'frei0r-inventory.json'}
        passed('two clean generations produce three byte-identical files')
        machine = json.loads(generated['frei0r-inventory.json'])
        assert machine['abi_inventory'] == capabilities['frei0r_inventory']
        assert machine['build']['executable_sha256'] == hashlib.sha256(binary.read_bytes()).hexdigest()
        assert machine['authored_use_tags'].keys() <= {row['canonical_id'] for row in rows}
        passed('machine inventory retains exact runtime facts and separates authored use tags')
        index = generated['frei0r-index.md'].decode()
        detail = generated['frei0r-reference.md'].decode()
        assert 'String controls remain unsupported' not in detail
        assert 'Use per-plugin operation flags to select saved transitions/composites and JavaScript Picture operations' in detail
        blocks = dict(re.findall(r'^## (builtin:[^\n]+)\n(.*?)(?=^## |\Z)', detail, re.M | re.S))
        assert blocks.keys() == {row['id'] for row in rows}
        for row in rows:
            assert index.count('(`'+row['id']+'`)') == 1
            controls = re.findall(r'^\| `(p[0-9]+)` \|', blocks[row['id']], re.M)
            assert controls == [p['id'] for p in row['parameters']], (row['id'], controls)
            assert 'Repeatability: `'+row['evaluation']['repeatability']+'`' in blocks[row['id']]
            if row['evaluation']['implementation_binding']:
                assert row['evaluation']['implementation_binding']['archive_sha256'] in blocks[row['id']]
            if row['canonical_id']=='rgbnoise' and row['evaluation']['implementation_binding']:
                assert 'not-reproducible' in blocks[row['id']] and 'process-global libc rand state' in blocks[row['id']]
            if row['kind'] == 'filter' and row['canonical_id'] not in machine['authored_use_tags']:
                assert '## Uncategorized filter' in index
        ordered = ['Transitions', 'Blend and compositing mixers', 'Correction', 'Stylization', 'Key and matte', 'Temporal effects', 'Generators', 'Uncategorized filter']
        positions = [index.index('## '+name+'\n') for name in ordered if '## '+name+'\n' in index]
        assert positions == sorted(positions)
        omissions = (capabilities['frei0r_inventory']['bundle'] or {}).get('omissions') or {}
        for reason, identifiers in omissions.items():
            assert reason in index and reason in detail
            assert all('`'+identifier+'`' in index for identifier in identifiers)
        passed('every ID and pN appears exactly once in order with uncategorized entries and omission reasons')
        if rows:
            changed = copy.deepcopy(capabilities)
            changed['frei0r_inventory']['plugins'].pop(0)
            path = root/'missing.json'
            path.write_text(json.dumps(changed))
            result = run([sys.executable, generator, '--capabilities', path, '--output', root/'rejected'], success=False)
            assert b'membership drift' in result.stderr
            (evidence/'missing-id.stderr').write_bytes(result.stderr)
            assert not (root/'rejected').exists()
            passed('missing embedded ID fails before any output is written')
            changed = copy.deepcopy(capabilities)
            control = next(p for row in changed['frei0r_inventory']['plugins'] for p in row['parameters'])
            control['id'] = 'p999'
            path.write_text(json.dumps(changed))
            result = run([sys.executable, generator, '--capabilities', path, '--output', root/'rejected'], success=False)
            assert b'ABI/pN mapping mismatch' in result.stderr
            passed('incorrect pN mapping fails instead of producing stale documentation')
            changed=copy.deepcopy(capabilities)
            row=next(r for r in changed['frei0r_inventory']['plugins'] if r['registered'])
            row['operations']['mixer']['supported']=not row['operations']['mixer']['supported']
            path.write_text(json.dumps(changed))
            result=run([sys.executable,generator,'--capabilities',path,'--output',root/'rejected'],success=False)
            assert b'native mixer support drift' in result.stderr
            passed('execution support drift fails before generating a contradictory guide')
        package = root/'installed'
        directory_provider = capabilities['frei0r_inventory']['bundle'] is None
        trace = root/'install-opened.trace'
        if directory_provider:
            plugins = root/'installer-home/.freej/plugins'
            plugins.mkdir(parents=True)
            source = root/'install-sentinel.c'
            source.write_text('#include <stdio.h>\n#include <stdlib.h>\n'
                              '__attribute__((constructor)) static void opened(void) {\n'
                              'const char *p=getenv("FREEJ_INSTALL_TRACE"); if(p) { FILE *f=fopen(p,"a"); if(f) {fputs("opened\\n",f);fclose(f);} } }\n')
            cache = dict(line.split('=', 1) for line in (build/'CMakeCache.txt').read_text().splitlines()
                         if '=' in line and not line.startswith(('#', '//')))
            compiler = cache['CMAKE_C_COMPILER:FILEPATH']
            compile_command = [compiler, '-fPIC', '-c', source, '-o', root/'install-sentinel.o']
            if shutil.which('ccache'):
                compile_command.insert(0, 'ccache')
            run(compile_command)
            run([compiler, '-shared', root/'install-sentinel.o', '-o', plugins/'install-sentinel.so'])
            env.update(HOME=str(root/'installer-home'), FREEJ_INSTALL_TRACE=str(trace))
        else:
            shared_output = build/'doc/frei0r-catalog'
            shared_output.mkdir(parents=True, exist_ok=True)
            for name in generated:
                (shared_output/name).write_text('stale shared custom-target output\n')
        run(['cmake', '--install', build, '--prefix', package])
        if directory_provider:
            (evidence/'install-sentinel.trace').write_bytes(trace.read_bytes() if trace.exists() else b'')
            assert not trace.exists(), 'DIRECTORY installation opened the installer HOME sentinel'
        skill = package/'share/doc/freej/skills/freej-edit'
        assert (skill/'scripts/frei0r-use-tags.json').is_file()
        installed_output = root/'installed-output'
        run([sys.executable, skill/'scripts/generate_frei0r_catalog.py', '--binary', package/'bin/freej', '--output', installed_output])
        installed = contents(installed_output)
        installed_machine = json.loads(installed['frei0r-inventory.json'])
        for name, data in installed.items():
            if directory_provider:
                assert not (skill/'references'/name).exists(), 'DIRECTORY install advertised embedded outputs'
            else:
                assert (skill/'references'/name).read_bytes() == data
        if directory_provider:
            assert trace.read_text() == 'opened\n', 'manual helper must still discover the benign sentinel'
            (evidence/'manual-sentinel.trace').write_bytes(trace.read_bytes())
            standalone = root/'directory-doc-configure'
            standalone.mkdir()
            (standalone/'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.24)\n'
                'project(DirectoryDocs NONE)\n'
                'set(PROJECT_SOURCE_DIR "'+str(repo)+'")\n'
                'set(CMAKE_INSTALL_DOCDIR share/doc/freej)\n'
                'set(CMAKE_INSTALL_MANDIR share/man)\n'
                'set(FREEJ_FREI0R_BUNDLED OFF)\n'
                'add_subdirectory("'+str(repo/'doc')+'" docs)\n')
            run(['cmake', '-S', standalone, '-B', root/'directory-doc-build', '-DCMAKE_DISABLE_FIND_PACKAGE_Python3=TRUE'])
            passed('DIRECTORY install never opens its HOME sentinel or requires Python/catalog outputs; manual helper still works')
        else:
            manifest = (build/'install_manifest.txt').read_text().splitlines()
            (evidence/'install-manifest.txt').write_text('\n'.join(manifest)+'\n')
            for name in generated:
                assert str(skill/'references'/name) in manifest, 'generated catalog missing from install manifest'
                assert (shared_output/name).read_text() == 'stale shared custom-target output\n'
            run(['cmake', '--build', build, '--target', 'freej-frei0r-catalog'])
            assert contents(shared_output) == generated
            # A second staged install gets a distinct binary identity without
            # changing executable code: ELF permits trailing fixture bytes.
            staged = root/'destdir'
            relocated = staged/'relocated'
            (relocated/'bin').mkdir(parents=True)
            relocated_binary = relocated/'bin/freej'
            relocated_binary.write_bytes((package/'bin/freej').read_bytes()+b'\nCATALOG_IDENTITY_FIXTURE\n')
            env['DESTDIR'] = str(staged)
            try:
                run(['cmake', '-DCMAKE_INSTALL_PREFIX=/relocated', '-DFREEJ_CATALOG_INSTALL_BINARY=TRUE', '-P',
                     build/'doc/generate-frei0r-catalog-Release.cmake'])
            finally:
                env.pop('DESTDIR')
            alternate = json.loads((relocated/'share/doc/freej/skills/freej-edit/references/frei0r-inventory.json').read_text())
            (evidence/'relocated-inventory.json').write_text(json.dumps(alternate, sort_keys=True, indent=2)+'\n')
            assert alternate['build']['executable_sha256'] == hashlib.sha256(relocated_binary.read_bytes()).hexdigest()
            assert alternate['build']['executable_sha256'] != installed_machine['build']['executable_sha256']
            assert contents(shared_output) == generated
            assert all((skill/'references'/name).read_bytes() == data for name, data in installed.items())
            assert not list((build/'doc').glob('frei0r-install-*')), 'owned install generation directory leaked'
            passed('BUNDLE install ignores shared output, retains manifest paths and isolates a different DESTDIR binary identity')
        assert installed_machine['build']['executable_sha256'] == hashlib.sha256((package/'bin/freej').read_bytes()).hexdigest()
        assert installed_machine['abi_inventory'] == capabilities['frei0r_inventory']
        from test_skill import check_skill_tree
        check_skill_tree(skill, package)
        packaging = (repo/'.github/scripts/package-static-runtime.sh').read_text()
        assert 'cp -a -- "$docs/skills/freej-edit" "$runtime/.agents/skills/"' in packaging
        passed('installed manual helper works and skill links resolve; no automatic DIRECTORY catalog' if directory_provider else
               'installed helper regenerates the same catalog; all skill links and runtime package input paths resolve')
        for name, data in generated.items():
            (evidence/name).write_bytes(data)
        (evidence/'installed').mkdir(exist_ok=True)
        for name, data in installed.items():
            (evidence/'installed'/name).write_bytes(data)
    print(f'{count} inventory guide checks passed; artifacts: {evidence}')


if __name__ == '__main__':
    main()
