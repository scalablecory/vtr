#!/usr/bin/env python3
"""Checks the build-target labels cmake/vtr.cmake gives the tests of a configured preset.

  build_target_labels.py PRESET TEST=TARGET ...   each TEST carries build-target:TARGET
  build_target_labels.py PRESET --unlabelled       lists the tests with no such label
  build_target_labels.py PRESET --check [--ratchet F] [--prune]
      every test of PRESET either names what `check.py test` builds for it (a
      `build-target:` label, `build-nothing`, or a command that is a binary of the build
      tree, read from CTestTestfile.cmake when ctest omits it) or is held in the ratchet
      (tools/check-deps/unlabelled-tests.json, by preset); a held test that now names its
      targets, or no longer exists, fails too, so the list only shrinks. --prune rewrites
      the ratchet without those. `ci.sh deps` runs it on linux-gcc.

Exit 0 when every TEST=TARGET pair holds (or --check finds nothing), 1 otherwise (one line
per problem). The pair form is the oracle of the vtr.cmake mutations in
tools/tests/check_mutations.json: run it after `cmake --preset PRESET`. Reads ctest's JSON
and the CTestTestfile.cmake files only; builds nothing."""
import importlib.util
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RATCHET = os.path.join(ROOT, 'tools', 'check-deps', 'unlabelled-tests.json')


def load_check():
    spec = importlib.util.spec_from_file_location(
        'vtr_check_py', os.path.join(ROOT, 'tools', 'check.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def ctest_tests(preset, root=ROOT):
    """ctest's JSON test list of a configured preset."""
    out = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=root,
                         capture_output=True, text=True, check=True).stdout
    return json.loads(out).get('tests', [])


def labels_by_test(preset):
    result = {}
    for t in ctest_tests(preset):
        labels = next((p['value'] for p in t.get('properties', []) if p['name'] == 'LABELS'),
                      [])
        result[t['name']] = [l[len('build-target:'):] for l in labels
                             if l.startswith('build-target:')]
    return result


def file_commands(build_dir, check):
    """{test: [executable]} of every add_test in the CTestTestfile.cmake files under
    build_dir (what check.py reads when ctest's JSON has no command)."""
    found = {}
    for d, _, files in os.walk(build_dir):
        if 'CTestTestfile.cmake' in files:
            with open(os.path.join(d, 'CTestTestfile.cmake'), errors='replace') as f:
                for m in check._CTEST_ADD.finditer(f.read()):
                    found.setdefault(m.group(1) or m.group(2), [m.group(3)])
    return found


def unlabelled(tests, build_dir, commands, check):
    """{test: why} of the tests for which `check.py test` would build the whole tree."""
    out = {}
    for t in tests:
        props = {p['name']: p.get('value') for p in t.get('properties', [])}
        command = t.get('command') or commands.get(t['name'], [])
        try:
            if check.test_build_targets(command, props, build_dir) is None:
                out[t['name']] = 'no build-target: label'
        except ValueError as e:
            out[t['name']] = str(e)
    return out


def ratchet_problems(found, held):
    """Lines for each test found that the ratchet does not hold, and each held one no
    longer found; and the held list without the latter."""
    lines = ['%s: %s; `check.py test %s` would build the whole tree (cmake/README.md, '
             '"Test labels": add build-target:TARGET or build-nothing)' % (n, found[n], n)
             for n in sorted(found) if n not in held]
    stale = [n for n in held if n not in found]
    lines += ['%s: held in the ratchet, but it names its targets now or is gone '
              '(--prune drops it)' % n for n in stale]
    return lines, [n for n in held if n in found]


def cmd_check(preset, ratchet_path, prune, root=ROOT, tests=None, out=print):
    check = load_check()
    build_dir = os.path.join(root, 'build', preset)
    if tests is None:
        tests = ctest_tests(preset, root)
    found = unlabelled(tests, build_dir, file_commands(build_dir, check), check)
    with open(ratchet_path) as f:
        ratchet = json.load(f)
    held = ratchet.get(preset, [])
    lines, kept = ratchet_problems(found, held)
    if prune and kept != held:
        ratchet[preset] = kept
        with open(ratchet_path, 'w') as f:
            f.write(json.dumps(ratchet, indent=1) + '\n')
        out('build_target_labels: dropped %d tests from %s'
            % (len(held) - len(kept), os.path.relpath(ratchet_path, root)))
        lines = [l for l in lines if 'held in the ratchet' not in l]
    for line in lines:
        out('[FAIL] ' + line)
    out('build_target_labels: %d of %d %s tests name no targets, %d held in the ratchet'
        % (len(found), len(tests), preset, len(kept)))
    return 1 if lines else 0


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    if argv[1] == '--check':
        rest = argv[2:]
        ratchet = RATCHET
        if '--ratchet' in rest:
            ratchet = rest[rest.index('--ratchet') + 1]
        return cmd_check(argv[0], ratchet, '--prune' in rest)
    have = labels_by_test(argv[0])
    if argv[1] == '--unlabelled':
        names = sorted(n for n, targets in have.items() if not targets)
        print('%d of %d tests have no build-target label' % (len(names), len(have)))
        for n in names:
            print('  ' + n)
        return 0
    missing = 0
    for pair in argv[1:]:
        test, _, target = pair.partition('=')
        if target not in have.get(test, []):
            print('%s: no build-target:%s (has %s)' % (test, target, have.get(test)))
            missing += 1
    print('%d of %d labels present' % (len(argv) - 1 - missing, len(argv) - 1))
    return 1 if missing else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
