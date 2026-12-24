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
      the ratchet without those. And the targets a test names make every file of the build
      tree that its command names: with one label missing, the test passes where the file
      was built before and fails in a fresh tree.
  build_target_labels.py --configured --check [--ratchet F]
      that for linux-gcc and each preset without an operating system that is configured
      here, whose tests are the QEMU scripts; one that is not, or predates a CMake change,
      is a [skip] line. `ci.sh deps` runs it.

Exit 0 when every TEST=TARGET pair holds (or --check finds nothing), 1 otherwise (one line
per problem). The pair form is the oracle of the vtr.cmake mutations in
tools/tests/check_mutations.json: run it after `cmake --preset PRESET`. Reads ctest's JSON,
the CTestTestfile.cmake files and build.ninja only; builds nothing."""
import importlib.util
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import cmake_tests  # noqa: E402  whether a tree predates a CMake change
from reach import EDGE, PATH  # noqa: E402  the lines of build.ninja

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
    """{test: command} of every add_test in the CTestTestfile.cmake files under build_dir,
    with its arguments (check.py, which reads them when ctest's JSON has no command, needs
    the executable alone)."""
    found = {}
    for d, _, files in os.walk(build_dir):
        if 'CTestTestfile.cmake' in files:
            with open(os.path.join(d, 'CTestTestfile.cmake'), errors='replace') as f:
                text = f.read()
                for m in check._CTEST_ADD.finditer(text):
                    rest = text[m.end(3) + 1:].partition('\n')[0]
                    found.setdefault(m.group(1) or m.group(2),
                                     [m.group(3)] + re.findall(r'"([^"]*)"', rest))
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


class Makes:
    """What the build steps of a configured tree make, from its build.ninja: `inputs` of
    each output, and `after`, the outputs of the step whose POST_BUILD names a file (an
    image made of a linked program is no output that ninja knows). Paths are absolute."""

    def __init__(self, build_dir):
        self.build_dir = build_dir
        self.inputs, self.after, self.closures = {}, {}, {}
        path = os.path.join(build_dir, 'build.ninja')
        if not os.path.isfile(path):
            return
        outputs = []
        with open(path, errors='replace') as f:
            for line in f:
                m = EDGE.match(line)
                if m:
                    # ${cmake_ninja_workdir}x is x again, by its absolute path.
                    outputs = [self.path(p) for p in PATH.findall(
                        m.group(1).replace('${cmake_ninja_workdir}', '').replace('|', ' '))]
                    inputs = [self.path(p) for p in PATH.findall(m.group(3).replace('|', ' '))]
                    for o in outputs:
                        self.inputs.setdefault(o, set()).update(inputs)
                elif line.startswith('  POST_BUILD = '):
                    line = re.sub(r'\bcd \S+ &&', '', line)  # a directory, not a file made
                    for word in re.findall(r'[^\s"\'=;&|]+', line):
                        if word.startswith(build_dir + os.sep):
                            self.after.setdefault(os.path.normpath(word), set()).update(outputs)

    def path(self, name):
        return os.path.normpath(os.path.join(self.build_dir, re.sub(r'\$(.)', r'\1', name)))

    def of(self, targets):
        """Every output that building `targets` brings up to date."""
        key = frozenset(targets)
        if key not in self.closures:
            todo = [o for o in self.inputs if os.path.basename(o) in key]
            seen = set(todo)
            while todo:
                for i in self.inputs.get(todo.pop(), ()):
                    if i not in seen:
                        seen.add(i)
                        todo.append(i)
            self.closures[key] = seen
        return self.closures[key]

    def missing(self, command, targets):
        """The files of the build tree that `command` names and some build step makes, but
        not one of those for `targets`."""
        out = []
        for word in dict.fromkeys(w for a in command for w in re.split(r'[=,\s]', a)):
            if not word.startswith(self.build_dir + os.sep):
                continue
            file = os.path.normpath(word)
            # A step's own output that a POST_BUILD names is one it only reads or runs.
            makers = {file} if file in self.inputs else self.after.get(file, set())
            if makers and not makers & self.of(targets):
                out.append(os.path.relpath(file, self.build_dir))
        return out


def uncovered(tests, build_dir, commands, check):
    """{test: why} of the tests whose labels leave out a file of the build tree that the
    command names."""
    makes, out = Makes(build_dir), {}
    for t in tests:
        props = {p['name']: p.get('value') for p in t.get('properties', [])}
        words = t.get('command') or commands.get(t['name'], [])
        try:
            targets = check.test_build_targets(words, props, build_dir)
        except ValueError:
            continue  # `unlabelled` names it
        if targets is None:
            continue  # so it builds the whole tree
        files = makes.missing(words, targets)
        if files:
            out[t['name']] = files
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
    commands = file_commands(build_dir, check)
    found = unlabelled(tests, build_dir, commands, check)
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
    for name, files in sorted(uncovered(tests, build_dir, commands, check).items()):
        lines.append('%s: its command names %s, which none of its targets makes: add the '
                     'build-target: label of what does, or it fails in a fresh tree (%s; '
                     'cmake/README.md, "Test labels")' % (name, ', '.join(files), preset))
    for line in lines:
        out('[FAIL] ' + line)
    out('build_target_labels: %d of %d %s tests name no targets, %d held in the ratchet'
        % (len(found), len(tests), preset, len(kept)))
    return 1 if lines else 0


def cmd_configured(ratchet_path, root=ROOT, tests_of=ctest_tests, out=print):
    """cmd_check of linux-gcc and of each configured preset without an operating system.
    linux-gcc must be there: without it nothing is checked, which is a failure."""
    status = 0
    for preset in ('linux-gcc',) + load_check().NO_OS:
        there = os.path.isfile(os.path.join(root, 'build', preset, 'CTestTestfile.cmake'))
        if there and not cmake_tests.ctest_stale(preset, root):
            status |= cmd_check(preset, ratchet_path, False, root, tests_of(preset, root), out)
        else:
            must = preset == 'linux-gcc'
            status |= must
            out('[%s] build_target_labels: %s %s' % (
                'FAIL' if must else 'skip', preset,
                'predates a CMake change (configure it)' if there else 'is not configured'))
    return int(status)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    if argv[1] == '--check':
        rest = argv[2:]
        ratchet = RATCHET
        if '--ratchet' in rest:
            ratchet = rest[rest.index('--ratchet') + 1]
        if argv[0] == '--configured':
            return cmd_configured(ratchet)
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
