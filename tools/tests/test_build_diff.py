"""tools/build_diff.py: what programs are made from in two trees, in a small CMake repository of the
test's own, configured and not built. Mutations: tools/tests/build_diff_mutations.json."""
import contextlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import build_diff  # noqa: E402

CMAKE = '''cmake_minimum_required(VERSION 3.20)
project(x C)
add_library(part STATIC part.c)
add_executable(a_test a.c %s)
add_executable(b_test a.c %s)
target_link_libraries(a_test part)
'''
PRESETS = {'version': 3, 'configurePresets': [
    {'name': 'host', 'generator': 'Ninja', 'binaryDir': '${sourceDir}/build/${presetName}'}]}


@unittest.skipUnless(shutil.which('ninja') and shutil.which('cmake'), 'no cmake or ninja')
class BuildDiff(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.tmp = Path(d.name)
        self.root = self.tmp / 'repo'
        self.root.mkdir()
        self.git('init', '-q', '-b', 'main')
        self.write('.gitignore', 'build/\n')
        self.write('CMakePresets.json', json.dumps(PRESETS))
        for name in ('a', 'part', 'guard'):
            self.write(name + '.c', 'int %s(void) { return 0; }\n' % name)
        self.write('CMakeLists.txt', CMAKE % ('guard.c', 'guard.c'))
        self.git('add', '-A')
        self.git('commit', '-qm', 'x')

    def git(self, *args):
        subprocess.run(['git', '-C', str(self.root), '-c', 'user.name=t', '-c',
                        'user.email=t@example.invalid', *args], check=True, capture_output=True)

    def write(self, path, text):
        (self.root / path).write_text(text)

    def run_it(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = build_diff.main(['host', *args], str(self.root), str(self.tmp / 'at'))
        return status, out.getvalue().splitlines()

    def test_a_lost_source_is_named_with_its_programs(self):
        self.assertEqual(self.run_it(), (0, [
            self.last(' 3 and 3 program(s) and libraries, no difference')]))
        self.write('CMakeLists.txt', CMAKE % ('', '') + 'add_executable(c_test a.c)\n'
                   'target_compile_definitions(b_test PRIVATE ONE TWO)\n'
                   'target_link_libraries(b_test part)\n')
        status, out = self.run_it()
        self.assertEqual((status, out), (1, [
            '+ built: 1 program(s): c_test',
            '- source guard.c   2 program(s): a_test, b_test',
            '+ links libpart.a   1 program(s): b_test',
            '+ compiles with -DONE, -DTWO   1 program(s): b_test',
            self.last(' 4 and 3 program(s) and libraries')]))
        self.assertEqual(self.run_it('^a')[1][:-1], ['- source guard.c   1 program(s): a_test'])
        # Two commits: the checkout does not count.
        self.git('commit', '-qam', 'y')
        self.write('CMakeLists.txt', 'broken(')
        self.assertEqual(self.run_it('^c', '--base', 'HEAD', '--to', 'HEAD~1')[1][0],
                         '- built: 1 program(s): c_test')
        self.assertEqual(list((self.tmp / 'at').iterdir()), [])

    def last(self, end):
        sha = subprocess.run(['git', '-C', str(self.root), 'rev-parse', 'HEAD'], text=True,
                             capture_output=True, check=True).stdout[:12]
        return 'build_diff: host, this checkout against %s:%s' % (sha, end)

    def test_a_tree_that_cannot_be_configured_is_no_difference_found(self):
        self.write('CMakeLists.txt', 'broken(')
        status, out = self.run_it()
        self.assertEqual(status, 2)
        self.assertIn('[FAIL] configure of this checkout failed', out[0])
        self.assertEqual(self.run_it('--base', 'no-such')[0], 2)
        with contextlib.redirect_stdout(io.StringIO()) as text:
            self.assertEqual(build_diff.main(['nothing', '--base', 'HEAD'], str(self.root),
                                             str(self.tmp / 'at')), 2)
        self.assertIn('has no preset nothing', text.getvalue())


class Report(unittest.TestCase):
    def test_a_long_line_says_how_many_it_leaves_out(self):
        changed = {('-', 'source', 'g.c'): ['d/p%02d' % i for i in range(10)]}
        for whole, end in ((False, 'p07, and 2 more (--all)'), (True, 'p08, p09')):
            out = []
            self.assertTrue(build_diff.report([], [], changed, whole, out.append))
            self.assertTrue(out[0].startswith('- source g.c   10 program(s): p00, '), out)
            self.assertTrue(out[0].endswith(end), out)

    def test_the_place_of_a_checkout_is_no_difference(self):
        with tempfile.TemporaryDirectory() as d:
            tree, link = Path(d).resolve() / 'tree', Path(d).resolve() / 'link'
            tree.mkdir()
            link.symlink_to(tree)
            text = 'build a.o: C_COMPILER__a_ %s/a.c || o\n  FLAGS = -I%s/i -g\n\n' \
                   'build a: C_EXECUTABLE_LINKER__a_ a.o | l.a\n  LINK_LIBRARIES = l.a\n' % (
                       tree, link)  # CMake writes the one or the other
            self.assertEqual(build_diff.parse(text, str(link)), {'a': {
                ('source', 'a.c'), ('compiles with', '-Ii'), ('compiles with', '-g'),
                ('links', 'l.a')}})


if __name__ == '__main__':
    unittest.main()
