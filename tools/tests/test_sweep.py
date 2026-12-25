"""tools/sweep.py on a fixture tree: a hand-written build.ninja and compile database, whose
compiler is a script that answers by what the source includes."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import sweep  # noqa: E402

A = 'libraries/core/a/include/vtr/a/a.hpp'
LATE = 'libraries/core/a/include/vtr/a/late.hpp'
REFUSES = 'libraries/core/a/include/vtr/a/refuses.hpp'
WRITTEN = 'libraries/core/a/include/vtr/a/written.hpp'
W = 'hal/windows/w/include/vtr/w/w.hpp'
HEADERS = (A, LATE, REFUSES, WRITTEN, W)
SOURCES = {
    'libraries/core/a/src/a.cpp': '#include <vtr/a/a.hpp>\n',
    'libraries/core/a/tests/a_test.cpp': '#include <vtr/a/a.hpp>\n// BAD\n',
    'libraries/core/b/src/b.cpp': '#include <vtr/a/a.hpp>\n// BAD\n',
    'libraries/core/b/src/other.cpp': '// BAD\n',
}
# Two errors of one place are one; `late.hpp` needs what another header brings.
CC = r'''#!%s
import os, re, sys
args = sys.argv[1:]
with open(os.path.join(%r, 'ran'), 'a') as f:
    f.write(' '.join(args) + '\n')
source = open([a for a in args if a.endswith('.cpp')][0]).read()
errors = []
if 'BAD' in source:
    errors += ['%s/libraries/core/a/include/vtr/a/a.hpp:7:3: error: no member f'] * 2
if 'late.hpp' in source:
    errors += ['%s/libraries/core/a/include/vtr/a/late.hpp:2:1: error: span is unknown',
               '%s/libraries/core/a/include/vtr/a/late.hpp:9:1: error: and so is out']
if 'refuses.hpp' in source:
    errors += ['%s/libraries/core/a/include/vtr/a/refuses.hpp:1:2: error: #error "not alone"']
if 'written.hpp' in source:
    errors += ["%s/libraries/core/a/include/vtr/a/written.hpp:1:1: fatal error: "
               "'vtr/a/made.hpp' file not found"]
if 'crash' in source:
    print('killed', file=sys.stderr)
    sys.exit(4)
print('\n'.join(errors), file=sys.stderr)
sys.exit(bool(errors))
'''


class Tree(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = there.name
        for h in HEADERS:
            self.write(h, '')
        for path, text in SOURCES.items():
            self.write(path, text)
        self.write('.gitignore', 'build/\n')
        self.cc = self.root + '/build/cc'
        self.write('build/cc', CC % (sys.executable, self.root + '/build', *[self.root] * 5))
        Path(self.cc).chmod(0o755)
        self.configure('p', SOURCES)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        one = patch.object(check, 'ROOT', self.root)
        one.start()
        self.addCleanup(one.stop)

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def configure(self, preset, sources):
        ninja, units = 'rule CXX_COMPILER__x\n  command = false\n', []
        for i, s in enumerate(sources):
            ninja += 'build %d.o: CXX_COMPILER__x %s/%s\n' % (i, self.root, s)
            units.append({'directory': '%s/build/%s' % (self.root, preset),
                          'file': '%s/%s' % (self.root, s), 'output': '%d.o' % i,
                          'command': '%s -DP=%s -I%s/libraries/core/a/include -MD -MF %d.d -o '
                                     '%d.o -c %s/%s' % (self.cc, preset, self.root, i, i,
                                                        self.root, s)})
        self.write('build/%s/build.ninja' % preset, ninja)
        self.write('build/%s/compile_commands.json' % preset, json.dumps(units))

    def ran(self):
        path = Path(self.root, 'build/ran')
        lines = path.read_text().splitlines() if path.exists() else []
        path.unlink(missing_ok=True)
        return lines

    def told(self, call, *args, **how):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            status = call(*args, root=self.root, **how)
        return status, out.getvalue()


class Includers(Tree):
    def sweep(self, *names, preset='p', seconds=60):
        return self.told(sweep.includers, list(names), preset, 2, time.monotonic() + seconds)

    def test_an_error_that_several_sources_have_is_one_line(self):
        status, out = self.sweep(A)
        self.assertEqual(status, 1)
        self.assertEqual(out.count('no member f'), 1)
        self.assertIn(A + ':7: no member f (2: libraries/core/a/tests/a_test.cpp)\n', out)
        self.assertIn('[FAIL] sweep p, %s: 3 checked, 2 with an error, 1 distinct\n' % A, out)

    def test_names_are_all_told_when_asked_for(self):
        out = self.told(sweep.includers, [A], 'p', 2, time.monotonic() + 60, every=True)[1]
        self.assertIn(A + ':7: no member f (2)\n    libraries/core/a/tests/a_test.cpp\n'
                          '    libraries/core/b/src/b.cpp\n[FAIL]', out)

    def test_one_source_of_each_component_comes_before_the_rest(self):
        a, b, c = ('libraries/core/%s/src/' % n for n in 'abc')
        sources = [b + '2.cpp', c + '1.cpp', b + '1.cpp', a + '2.cpp', c + '2.cpp', a + '1.cpp']
        self.assertEqual(sweep.in_order(sources, {'libraries/core/b'}), [
            b + '1.cpp', b + '2.cpp', a + '1.cpp', c + '1.cpp', a + '2.cpp', c + '2.cpp'])
        with patch.object(sweep, 'run_all', return_value=[]) as run:
            self.write('libraries/core/b/src/a.cpp', '#include <vtr/a/a.hpp>\n')
            self.configure('p', [*SOURCES, 'libraries/core/b/src/a.cpp'])
            self.sweep(A)
        self.assertEqual([j[0] for j in run.call_args.args[0]], [
            'libraries/core/a/src/a.cpp', 'libraries/core/a/tests/a_test.cpp',
            'libraries/core/b/src/a.cpp', 'libraries/core/b/src/b.cpp'])

    def test_only_the_includers_are_checked_and_nothing_is_written(self):
        self.sweep(A)
        ran = self.ran()
        self.assertEqual(len(ran), 3)
        for line in ran:
            self.assertNotIn('other.cpp', line)
            self.assertIn('-fsyntax-only', line)
            self.assertNotIn(' -c ', line)
            self.assertNotIn('.d ', line)
            self.assertNotIn('.o ', line)

    def test_no_error_is_a_pass(self):
        self.write('libraries/core/a/tests/a_test.cpp', '#include <vtr/a/a.hpp>\n')
        self.write('libraries/core/b/src/b.cpp', '#include <vtr/a/a.hpp>\n')
        status, out = self.sweep('vtr/a/a.hpp')
        self.assertEqual(status, 0)
        self.assertIn('[ok] sweep p, %s: 3 checked, 0 with an error' % A, out)

    def test_what_the_time_limit_leaves_out_is_no_pass(self):
        status, out = self.sweep(A, seconds=-1)
        self.assertEqual((status, self.ran()), (2, []))
        self.assertIn('[INCOMPLETE] 3 not checked: the time was over (--limit)', out)
        self.assertIn('[INCOMPLETE] sweep p, %s: 0 checked' % A, out)

    def test_a_compiler_that_fails_without_an_error_line_is_an_error(self):
        self.write('libraries/core/b/src/b.cpp', '#include <vtr/a/a.hpp>\n// crash\n')
        self.assertIn('the compiler:4: killed (1: libraries/core/b/src/b.cpp)', self.sweep(A)[1])

    def test_a_preset_that_is_not_configured_is_no_pass(self):
        status, out = self.sweep(A, preset='q')
        self.assertEqual(status, 2)
        self.assertIn('q is not configured', out)


class Alone(Tree):
    def alone(self, *headers, presets=('p',)):
        return self.told(sweep.alone, list(headers), 2, time.monotonic() + 60, presets=presets)

    def test_each_is_the_only_one_of_a_source_compiled_as_a_test_of_its_component(self):
        self.assertEqual(self.alone(A)[0], 0)
        line, = self.ran()
        self.assertNotIn('/libraries/core/a/tests/', line)
        self.assertIn('-I%s/libraries/core/a/include' % self.root, line)
        self.assertIn('-I%s/hal/windows/w/include' % self.root, line)

    def test_its_first_error_is_told_and_not_what_follows(self):
        status, out = self.alone(A, LATE)
        self.assertEqual(status, 1)
        self.assertIn(LATE + ':2: span is unknown (1: ' + LATE, out)
        self.assertNotIn('and so is out', out)
        self.assertIn('2 checked, 1 with an error, 1 distinct', out)

    def test_one_that_refuses_to_be_alone_is_no_error(self):
        self.assertEqual(self.alone(REFUSES)[0], 0)

    def test_one_that_needs_a_header_not_written_yet_is_no_pass(self):
        status, out = self.alone(WRITTEN)
        self.assertEqual(status, 2)
        self.assertIn('[INCOMPLETE] 1 not checked, for vtr/a/made.hpp is not written yet', out)

    def test_a_missing_header_that_the_tree_has_is_an_error(self):
        self.write('libraries/core/c/include/vtr/a/made.hpp', '')
        self.assertEqual(self.alone(WRITTEN)[0], 1)

    def test_one_that_no_configured_preset_compiles_is_no_pass(self):
        status, out = self.alone(A, W)
        self.assertEqual(status, 2)
        self.assertIn('[INCOMPLETE] no preset configured here compiles a source with the '
                      'directory of 1: ' + W, out)

    def test_what_was_not_checked_is_handed_back(self):
        unchecked = []
        self.told(sweep.alone, [A, LATE, WRITTEN, W], 2, time.monotonic() + 60, presets=('p',),
                  unchecked=unchecked)
        self.assertEqual(sorted(unchecked), sorted([WRITTEN, W]))
        unchecked = []
        self.told(sweep.alone, [A], 2, time.monotonic() - 1, presets=('p',), unchecked=unchecked)
        self.assertEqual(unchecked, [A])

    def test_the_first_preset_that_has_its_component_compiles_it(self):
        self.configure('q', SOURCES)
        self.alone(A, presets=('none', 'q', 'p'))
        line, = self.ran()
        self.assertIn('-DP=q', line)

    def test_the_headers_of_the_tree_and_those_that_changed(self):
        def git(*args):
            subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                           cwd=self.root, check=True, capture_output=True)
        self.write('libraries/core/a/include/vtr/a/detail/d.hpp', '')
        self.write('libraries/core/a/tests/t.hpp', '')
        git('add', '-A')
        git('commit', '-qm', 'x')
        self.assertEqual(sweep.public_headers(self.root), sorted(HEADERS))
        self.write(LATE, 'changed')
        self.write('libraries/core/b/include/vtr/b/new.hpp', '')
        Path(self.root, REFUSES).unlink()
        self.assertEqual(sweep.public_headers(self.root, 'HEAD'),
                         [LATE, 'libraries/core/b/include/vtr/b/new.hpp'])


class CommandLine(unittest.TestCase):
    def status(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                return sweep.main(list(args)), out.getvalue()
            except SystemExit as e:
                return e.code, out.getvalue()

    def test_forms_that_do_not_go_together_are_refused(self):
        for args in ((), ('--alone',), ('--all',), ('--alone', '--all', '--changed'),
                     ('a.hpp', '--alone', '--all')):
            self.assertEqual(self.status(*args)[0], 2, args)

    def test_the_worst_preset_decides(self):
        for statuses, want in (((0, 0), 0), ((0, 2), 2), ((2, 1), 1)):
            with patch.object(sweep, 'includers', side_effect=statuses):
                self.assertEqual(self.status('a.hpp', '-p', 'linux-gcc,linux-clang')[0], want)

    def test_names_reaches_both_forms(self):
        for asked in (False, True):
            option = ['--names'] * asked
            with patch.object(sweep, 'includers', return_value=0) as one, \
                    patch.object(sweep, 'alone', return_value=0) as two:
                self.status('a.hpp', *option)
                self.status('--alone', '--all', *option)
            self.assertEqual((one.call_args.kwargs['every'], two.call_args.kwargs['every']),
                             (asked, asked))


if __name__ == '__main__':
    unittest.main()
