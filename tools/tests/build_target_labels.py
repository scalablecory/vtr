#!/usr/bin/env python3
"""Checks the build-target labels cmake/vtr.cmake gives the tests of a configured preset.

  build_target_labels.py PRESET TEST=TARGET ...   each TEST carries build-target:TARGET
  build_target_labels.py PRESET --unlabelled       lists the tests with no such label

Exit 0 when every TEST=TARGET pair holds, 1 otherwise (one line per missing label). The
oracle of the vtr.cmake mutations in tools/tests/check_mutations.json: run it after
`cmake --preset PRESET`. Reads ctest's JSON only; builds nothing."""
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def labels_by_test(preset):
    out = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                         capture_output=True, text=True, check=True).stdout
    result = {}
    for t in json.loads(out).get('tests', []):
        labels = next((p['value'] for p in t.get('properties', []) if p['name'] == 'LABELS'),
                      [])
        result[t['name']] = [l[len('build-target:'):] for l in labels
                             if l.startswith('build-target:')]
    return result


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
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
