"""tools/reach.py: which units include a header, which tests are built from it, and each thing
that makes the answer incomplete. The tree and its build.ninja are hand-written; ninja only
reads them."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import reach  # noqa: E402

DEEP = 'libraries/core/a/include/vtr/a/deep.hpp'
TREE = {
    DEEP: '',
    'libraries/core/a/include/vtr/a/a.hpp': '#include <vtr/a/deep.hpp>\n',
    'libraries/core/a/src/a.cpp': '#include <vtr/a/a.hpp>\n',
    'libraries/core/a/tests/a_test.cpp': '#if 0\n#include <vtr/a/a.hpp>\n#endif\n',
    'libraries/core/a/tests/refused.cpp': '#include <vtr/a/a.hpp>\n',
    'libraries/core/a/tests/hook.hpp': '',
    'libraries/core/b/src/b.cpp': '#include B_HOOK\n',
    'libraries/core/b/src/plain.cpp': '#include <vector>\n#include <vtr/b/written.hpp>\n',
    # Two headers of one name: the public one does not hide that of an example directory.
    'libraries/core/b/examples/keys.hpp': '',
    'libraries/core/w/include/keys.hpp': '',
    'libraries/core/c/tests/keys_test.cpp': '#include "keys.hpp"\n',
    'libraries/core/c/src/image.cpp': '#include <vtr/a/deep.hpp>\n',
    'page.html': '',
    'build/p/gen/vtr/b/written.hpp': '#include <vtr/a/deep.hpp>\n',
    '.gitignore': 'build/\n',
}
NINJA = r'''
rule CXX_COMPILER__x
  command = false
rule LINK
  command = false
rule RERUN
  command = false
  generator = 1
build vtr/a/CMakeFiles/vtr_a.dir/a.o: CXX_COMPILER__x @R/libraries/core/a/src/a.cpp || order
build vtr/a/libvtr_a.a: LINK vtr/a/CMakeFiles/vtr_a.dir/a.o
build vtr/a/CMakeFiles/a_test.dir/t.o: CXX_COMPILER__x @R/libraries/core/a/tests/a_test.cpp
build vtr/a/a_test: LINK vtr/a/CMakeFiles/a_test.dir/t.o | vtr/a/libvtr_a.a
build vtr/b/CMakeFiles/b.dir/b.o: CXX_COMPILER__x @R/libraries/core/b/src/b.cpp
  DEFINES = -DB_HOOK=\"@R/libraries/core/a/tests/hook.hpp\"
build vtr/b/b_app: LINK vtr/b/CMakeFiles/b.dir/b.o || vtr/a/a_test
build vtr/b/CMakeFiles/plain.dir/p.o: CXX_COMPILER__x @R/libraries/core/b/src/plain.cpp
  INCLUDES = -I@R/build/p/gen
build vtr/b/plain$ app: LINK vtr/b/CMakeFiles/plain.dir/p.o
build b_image: phony vtr/b/plain$ app
build vtr/c/CMakeFiles/keys.dir/k.o: CXX_COMPILER__x @R/libraries/core/c/tests/keys_test.cpp
build order: phony
build build.ninja: RERUN | @R/page.html
'''
OTHER = '''
rule CXX_COMPILER__x
  command = false
build i.o: CXX_COMPILER__x @R/libraries/core/c/src/image.cpp
'''


def test(name, *command, labels=()):
    return {'name': name, 'command': list(command),
            'properties': [{'name': 'LABELS', 'value': list(labels)}]}


class Tree(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = self.dir.name
        for path, text in TREE.items():
            self.write(path, text)
        self.write('build/p/build.ninja', NINJA)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text.replace('@R', self.root))

    def reach(self):
        return reach.Reach(self.root, 'p')

    def units(self, *headers):
        r = self.reach()
        return sorted(r.units(r.of(headers)))


class Units(Tree):
    def test_a_chain_an_if_and_a_generated_header_in_between(self):
        self.assertEqual(self.units(DEEP), [
            'libraries/core/a/src/a.cpp', 'libraries/core/a/tests/a_test.cpp',
            'libraries/core/b/src/plain.cpp'])

    def test_a_header_named_by_a_macro_of_the_unit(self):
        self.assertEqual(self.units('libraries/core/a/tests/hook.hpp'),
                         ['libraries/core/b/src/b.cpp'])

    def test_a_header_whose_name_a_public_one_has_too(self):
        for h in ('libraries/core/b/examples/keys.hpp', 'libraries/core/w/include/keys.hpp'):
            self.assertEqual(self.units(h), ['libraries/core/c/tests/keys_test.cpp'])

    def test_a_header_that_only_ninja_knows_of(self):
        out = ('vtr/b/CMakeFiles/b.dir/b.o: #deps 2, deps mtime 1 (VALID)\n'
               '    %s/libraries/core/b/src/b.cpp\n    %s/%s\n' % (self.root, self.root, DEEP))
        real = subprocess.run

        def run(cmd, **kw):
            return SimpleNamespace(stdout=out) if cmd[0] == 'ninja' else real(cmd, **kw)
        with patch.object(reach.subprocess, 'run', run):
            r = self.reach()
        self.assertIn('build/p/vtr/b/CMakeFiles/b.dir/b.o', r.of([DEEP]))

    def test_what_is_only_built_before_is_not_made_of_it(self):
        reached = self.reach().of([DEEP])
        self.assertIn('build/p/vtr/a/a_test', reached)
        self.assertNotIn('build/p/vtr/b/b_app', reached)


class Gaps(Tree):
    def gaps(self, *headers, judged=()):
        r = self.reach()
        return r.gaps(r.of(headers), judged)

    def test_none_for_a_header_whose_every_unit_is_known(self):
        self.assertEqual(self.gaps('libraries/core/a/tests/hook.hpp'), [])

    def test_a_generated_header_that_is_not_written_yet(self):
        Path(self.root, 'build/p/gen/vtr/b/written.hpp').unlink()
        self.assertEqual(self.gaps('libraries/core/a/tests/hook.hpp'), [
            'vtr/b/written.hpp is generated and not written yet, so what it includes is not '
            'known: libraries/core/b/src/plain.cpp'])

    def test_not_one_that_no_unit_of_the_preset_includes(self):
        self.write('libraries/core/c/src/image.cpp', '#include <vtr/c/never.hpp>\n')
        self.assertEqual(self.gaps('libraries/core/a/tests/hook.hpp'), [])

    def test_sources_that_the_preset_does_not_compile(self):
        self.write('build/other/build.ninja', OTHER)
        self.assertEqual(self.gaps(DEEP), [
            'p does not compile 2 source(s) that include it: of them, other 1; no configured '
            'preset compiles libraries/core/a/tests/refused.cpp'])

    def test_not_a_source_that_a_test_compiles_when_it_runs(self):
        self.write('build/other/build.ninja', OTHER)
        self.assertEqual(self.gaps(DEEP, judged={'libraries/core/a/tests/refused.cpp'}), [
            'p does not compile 1 source(s) that include it: of them, other 1'])

    def test_sources_that_no_configured_preset_compiles(self):
        self.assertEqual(self.gaps(DEEP), [
            'p does not compile 2 source(s) that include it: no configured preset does '
            '(libraries/core/a/tests/refused.cpp, libraries/core/c/src/image.cpp)'])

    def test_a_file_that_cmake_reads_when_it_configures(self):
        self.assertEqual(self.gaps('page.html'), [
            'CMake reads it when p is configured, and what it makes of it is not known'])


class HeaderNames(Tree):
    def name(self, name):
        return reach.header_of(self.root, set(TREE), name)

    def test_a_path_or_the_name_an_include_gives(self):
        self.assertEqual(self.name(DEEP), DEEP)
        self.assertEqual(self.name(self.root + '/' + DEEP), DEEP)
        self.assertEqual(self.name('vtr/a/deep.hpp'), DEEP)

    def test_a_name_of_two_files_or_of_none_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'more than one file: .*b/examples.*w/include'):
            self.name('keys.hpp')
        with self.assertRaisesRegex(ValueError, 'no tracked file'):
            self.name('vtr/a/gone.hpp')


class Commands(Tree):
    """The commands on the fixture tree, ctest's answer given."""

    def run_cmd(self, cmd, tests=(), **args):
        real = subprocess.run

        def run(command, **kw):
            if command[0] == 'ctest':
                return SimpleNamespace(returncode=0, stdout=json.dumps({'tests': list(tests)}))
            return real(command, **kw)
        args = SimpleNamespace(**{'header': DEEP, 'preset': 'p', 'names': False, **args})
        out, err = io.StringIO(), io.StringIO()
        with patch.object(check, 'ROOT', self.root), patch.object(reach.subprocess, 'run', run), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = cmd(args, check)
        return status, out.getvalue(), err.getvalue()

    def listed(self):
        b, src = self.root + '/build/p/', self.root + '/libraries/core/a/tests/refused.cpp'
        return [test('a_test', b + 'vtr/a/a_test'), test('b_app', b + 'vtr/b/b_app'),
                test('image', 'python3', 'boot.py', labels=['build-target:b_image']),
                test('refused', 'g++', src, labels=['build-nothing']),
                test('script', 'python3', 'x.py', labels=['build-nothing'])]

    def test_affected_tests_names_programs_images_and_compile_checks(self):
        status, out, _ = self.run_cmd(reach.cmd_affected_tests, self.listed(), names=True)
        self.assertEqual((status, out), (0, 'a_test,image,refused\n'))

    def test_affected_tests_says_at_least_and_which_it_did_not_judge(self):
        _, out, err = self.run_cmd(reach.cmd_affected_tests,
                                   self.listed() + [test('lost', 'python3', 'y.py')])
        self.assertIn('affected-tests: at least 3 of 6 tests of p are built from %s:\n  a_test\n'
                      % DEEP, out)
        self.assertIn('[note] not judged, scripts that need no build: script\n', out)
        self.assertIn('[INCOMPLETE] 1 test(s) name no target, so whether they reach it is not '
                      'known: lost\n', err)

    def test_the_users_tests_are_built_from_the_headers_or_the_sources(self):
        def users(*dirs, tests=self.listed()):
            return self.run_cmd(lambda _, c: reach.users_tests(c, 'p', dirs), tests)
        got, _, err = users('libraries/core/a')
        self.assertEqual(got, ['a_test', 'image', 'refused'])
        self.assertIn('[INCOMPLETE] p does not compile', err)
        self.assertEqual(users('libraries/core/b')[0], ['b_app', 'image'])  # it has only src/
        self.assertEqual(users('libraries/core/c')[0], [])  # its test uses it from outside
        self.assertEqual(users('libraries/core/a', 'libraries/core/b')[0],
                         ['a_test', 'b_app', 'image', 'refused'])

    def test_a_complete_answer_does_not_say_at_least(self):
        _, out, err = self.run_cmd(reach.cmd_affected_tests, self.listed(),
                                   header='libraries/core/a/tests/hook.hpp')
        self.assertIn('affected-tests: 1 of 5 tests of p are built from', out)
        self.assertEqual(err, '')

    def test_a_program_not_built_yet_is_found_in_the_ctest_file(self):
        self.write('build/p/CTestTestfile.cmake',
                   'add_test([=[a_test]=] "@R/build/p/vtr/a/a_test")')
        got = self.run_cmd(reach.cmd_affected_tests, [test('a_test')], names=True)
        self.assertEqual(got[1], 'a_test\n')

    def test_includers_lists_the_targets_by_component(self):
        status, out, err = self.run_cmd(reach.cmd_includers)
        self.assertEqual(status, 0)
        self.assertIn('includers: at least 3 of 5 sources of p include %s: 3 objects in 3 targets'
                      % DEEP, out)
        self.assertIn('  libraries/core/a 2: a_test, vtr_a\n  libraries/core/b 1: plain\n', out)
        self.assertIn('[INCOMPLETE] p does not compile 2 source(s)', err)

    def test_a_preset_that_is_not_configured_is_said_and_fails(self):
        for cmd in (reach.cmd_includers, reach.cmd_affected_tests):
            status, out, err = self.run_cmd(cmd, preset='p,q')
            self.assertEqual(status, check.DID_NOT_RUN)
            self.assertIn('of p ', out)
            self.assertIn('[INCOMPLETE] q is not configured here', err)

    def test_a_build_older_than_its_cmake_files_is_said(self):
        with patch.object(check, 'planned_steps', return_value=1):
            _, _, err = self.run_cmd(reach.cmd_includers)
        self.assertIn('[INCOMPLETE] a CMake file changed since p was configured', err)

    def test_build_includers_builds_the_objects_and_nothing_else(self):
        args = SimpleNamespace(targets=[], preset='p', includers=DEEP, keep_going=True)
        out = io.StringIO()
        with patch.object(check, 'ROOT', self.root), contextlib.redirect_stdout(out), \
                contextlib.redirect_stderr(io.StringIO()), \
                patch.object(check, 'build', return_value=True) as build:
            self.assertEqual(check.cmd_build(args), 0)
        build.assert_called_once_with('p', [
            'vtr/a/CMakeFiles/a_test.dir/t.o', 'vtr/a/CMakeFiles/vtr_a.dir/a.o',
            'vtr/b/CMakeFiles/plain.dir/p.o'], True)
        self.assertIn('[note] --includers: at least 3 objects of p', out.getvalue())

    def test_build_includers_of_a_header_in_no_unit_builds_nothing(self):
        # Without a target `build` would go on to the whole tree.
        self.write('libraries/core/a/tests/alone.hpp', '')
        args = SimpleNamespace(targets=[], preset='p', keep_going=False, all=True,
                               includers='libraries/core/a/tests/alone.hpp')
        with patch.object(check, 'ROOT', self.root), patch.object(check, 'build') as build, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(check.cmd_build(args), 0)
        build.assert_not_called()


if __name__ == '__main__':
    unittest.main()
