"""tools/mutate/proven.py: which changes void a recorded verdict, on a small CMake project the
test builds, one change at a time; which verdicts are recorded; and `--skip-proven` on the
command line, with the tool copied into a repository of the test's own."""
import importlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))


def load(name):
    """tools/mutate/NAME under the package name vtr_mutate (test_mutate_since.py)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


proven = load('proven')
apply = load('apply')

CMAKE = '''cmake_minimum_required(VERSION 3.25)
project(t C)
enable_testing()
include(cmake/helpers.cmake)
add_subdirectory(lib)
'''
LIB = '''configure_file(made.h.in made.h)
add_library(x src/x.c)
target_include_directories(x PUBLIC include ${CMAKE_CURRENT_BINARY_DIR})
add_executable(x_test tests/x_test.c)
target_link_libraries(x_test x)
target_compile_definitions(x_test PRIVATE DATA="${CMAKE_SOURCE_DIR}/data")
helper_test(x_test $<TARGET_FILE:x_test>)
set_tests_properties(x_test PROPERTIES LABELS build-target:x_test)
helper_test(script python3 ${CMAKE_SOURCE_DIR}/scripts/run.py $<TARGET_FILE:x_test>)
set_tests_properties(script PROPERTIES LABELS build-target:x_test)
helper_test(tree python3 ${CMAKE_SOURCE_DIR}/scripts/run.py)
add_executable(late EXCLUDE_FROM_ALL src/late.c)
helper_test(late $<TARGET_FILE:late>)
'''
FILES = {
    '.gitignore': 'build/\n',
    'CMakeLists.txt': CMAKE,
    'CMakePresets.json': '{}\n',
    'cmake/helpers.cmake': 'function(helper_test name)\n'
                           '  add_test(NAME ${name} COMMAND ${ARGN})\nendfunction()\n',
    'lib/CMakeLists.txt': LIB,
    'lib/README.md': 'x\n',
    'lib/made.h.in': '#define MADE 1\n',
    'lib/include/x.h': 'int x(void);\n',
    'lib/src/x.c': '#include "x.h"\n#include "made.h"\nint x(void) { return MADE; }\n',
    'lib/src/late.c': 'int main(void) { return 0; }\n',
    'lib/tests/x_test.c': '#include "x.h"\nint main(void) { return x() != 1; }\n',
    'lib/tests/data.txt': '1\n',
    'lib/tests/mutations.json': '[]\n',
    'data/one.txt': '1\n',
    'other/file.txt': '1\n',
    'scripts/run.py': 'print(1)\n',
    'scripts/beside.py': 'print(1)\n',
    'tools/check.py': 'print(1)\n',
    'tools/used.py': 'print(1)\n',
}
ENTRY = {'file': 'lib/src/x.c', 'from': 'MADE;', 'to': '2;', 'test': 'x_test'}


def git(root, *args):
    return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args], cwd=root,
                          capture_output=True, text=True, check=True).stdout.strip()


def write(root, files):
    for path, text in files.items():
        p = Path(root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)


@unittest.skipUnless(shutil.which('cmake') and shutil.which('ninja'), 'needs cmake and ninja')
class Depends(unittest.TestCase):
    """The digest of an entry whose oracle is a ctest test."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.dir.cleanup)
        cls.root = os.path.realpath(cls.dir.name)
        write(cls.root, FILES)
        git(cls.root, 'init', '-q')
        git(cls.root, 'add', '-A')
        cls.build = os.path.join(cls.root, 'build', 'linux-gcc')
        for cmd in (['cmake', '-S', cls.root, '-B', cls.build, '-G', 'Ninja'],
                    ['ninja', '-C', cls.build]):
            subprocess.run(cmd, check=True, capture_output=True)

    def digest(self, **entry):
        return proven.Inputs(self.root).of({**ENTRY, **entry}, 'linux-gcc', None)

    def changed(self, path, **entry):
        """Whether the digest moves when a file changes, and comes back with the file."""
        before = self.digest(**entry)
        p = Path(self.root, path)
        old = p.read_text() if p.exists() else None
        p.write_text((old or '') + '\n')
        try:
            return self.digest(**entry) != before
        finally:
            p.unlink() if old is None else p.write_text(old)
            self.assertEqual(self.digest(**entry), before, path)

    def test_a_program_s_sources_headers_libraries_and_build_files(self):
        for path in ('lib/src/x.c', 'lib/include/x.h', 'lib/tests/x_test.c', 'lib/CMakeLists.txt',
                     'cmake/helpers.cmake', 'CMakePresets.json', 'build/linux-gcc/lib/made.h',
                     'lib/tests/data.txt', 'lib/tests/new.txt', 'data/one.txt', 'tools/check.py'):
            self.assertTrue(self.changed(path), path)
        for path in ('other/file.txt', 'lib/README.md', 'lib/tests/mutations.json',
                     'lib/src/late.c', 'scripts/run.py', 'tools/used.py'):
            self.assertFalse(self.changed(path), path)

    def test_a_mutated_file_the_test_does_not_read(self):
        self.assertTrue(self.changed('other/file.txt', file='other/file.txt'))

    def test_a_script_s_directories_targets_and_tools(self):
        for path in ('scripts/run.py', 'scripts/beside.py', 'lib/src/late.c', 'lib/src/x.c',
                     'build/linux-gcc/lib/made.h', 'tools/used.py'):
            self.assertTrue(self.changed(path, test='script'), path)
        self.assertFalse(self.changed('other/file.txt', test='script'))

    def test_each_test_of_a_list_counts(self):
        self.assertTrue(self.changed('scripts/run.py', test='x_test,script'))

    def test_a_command_reads_everything_but_specs(self):
        for path in ('other/file.txt', 'lib/README.md', 'untracked.txt'):
            self.assertTrue(self.changed(path, cmd='true'), path)
        self.assertFalse(self.changed('lib/tests/mutations.json', cmd='true'))
        self.assertFalse(self.changed('build/linux-gcc/lib/made.h', cmd='true'))

    def test_the_environment_the_tests_read(self):
        before = self.digest()
        for name in ('VTR_X', 'ASAN_OPTIONS', 'TEST_SEED', 'CXXFLAGS'):
            with mock.patch.dict(os.environ, {name: '1'}):
                self.assertNotEqual(self.digest(), before, name)
        with mock.patch.dict(os.environ, {'VTR_MUTATE_SAVE': 'x', 'SOMETHING': '1'}):
            self.assertEqual(self.digest(), before)

    def test_what_is_not_built_or_not_known_cannot_be_told(self):
        for test in ('late', 'tree', 'no_such_test'):  # not built; no target declared
            with self.assertRaises(proven.Unreadable, msg=test):
                self.digest(test=test)
        with self.assertRaises(proven.Unreadable):
            self.digest(preset='linux-clang')
        with self.assertRaises(proven.Unreadable):
            self.digest(file='gone.c')

    def test_an_object_not_built_yet_cannot_be_told(self):
        obj = Path(self.build, 'lib/CMakeFiles/x_test.dir/tests/x_test.c.o')
        kept = obj.stat(), obj.read_bytes()
        obj.unlink()
        try:
            with self.assertRaises(proven.Unreadable):
                self.digest()
        finally:
            obj.write_bytes(kept[1])
            os.utime(obj, ns=(kept[0].st_atime_ns, kept[0].st_mtime_ns))
        self.digest()

    def test_a_flag_and_a_property_of_the_test(self):
        before = self.digest()
        for path, old, new in (('build.ninja', '-DDATA=', '-DMORE -DDATA='),
                               ('lib/CTestTestfile.cmake', 'LABELS "', 'TIMEOUT "9" LABELS "')):
            p = Path(self.build, path)
            text = p.read_text()
            self.assertIn(old, text)
            p.write_text(text.replace(old, new))
            try:
                self.assertNotEqual(self.digest(), before, path)
            finally:
                p.write_text(text)

    def test_a_file_staged_and_then_edited_is_read_as_it_is(self):
        files = proven.Files(self.root)
        self.assertEqual(files.ids['data/one.txt'], git(self.root, 'hash-object',
                                                        'data/one.txt'))
        Path(self.root, 'data/one.txt').write_text('2\n')
        try:
            self.assertEqual(proven.Files(self.root).ids['data/one.txt'],
                             git(self.root, 'hash-object', 'data/one.txt'))
        finally:
            Path(self.root, 'data/one.txt').write_text('1\n')


class Fake:
    """An Inputs whose digests the test sets."""
    value = 'a'

    def __init__(self, root):
        self.at = Fake.value

    def of(self, m, preset, timeout):
        if self.at is None:
            raise proven.Unreadable('x')
        return self.at


class Records(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.tree = apply.Tree(d.name)
        Fake.value = 'a'

    def proofs(self, **kw):
        return proven.Proofs(self.tree, 'linux-gcc', make=Fake, **kw)

    def run_of(self, *verdicts, entry=ENTRY, stopped=False, after=None, unfinished=False):
        p = self.proofs()
        p.baseline([entry])
        for v in verdicts:
            p.start(entry)
            p.verdict(entry, v)
        if unfinished:
            p.start(entry)
        if after:
            Fake.value = after
        p.save(stopped)

    def is_proven(self, entry=ENTRY, **kw):
        entry = dict(entry)
        return self.proofs(**kw).proven([entry]) == {id(entry)}

    def test_a_kill_and_an_expected_survival_are_proofs(self):
        self.assertFalse(self.is_proven())
        self.run_of('killed')
        self.assertTrue(self.is_proven())
        e = dict(ENTRY, expect='survives')
        self.assertFalse(self.is_proven(e))
        self.run_of('expected', entry=e)
        self.assertTrue(self.is_proven(e))
        self.assertTrue(self.is_proven())  # the other record stays

    def test_other_verdicts_are_not_and_drop_an_older_proof(self):
        for verdict in ('survived', 'invalid', 'unexpected'):
            os.path.exists(proven.path_of(self.tree.save)) and os.remove(
                proven.path_of(self.tree.save))
            Fake.value = 'a'
            self.run_of('killed')
            Fake.value = 'b'
            self.run_of(verdict)
            self.assertFalse(self.is_proven(), verdict)
            Fake.value = 'a'
            self.assertFalse(self.is_proven(), verdict)

    def test_another_code_or_entry_is_not_proven(self):
        self.run_of('killed')
        for change in ({'to': '3;'}, {'from': 'E;'}, {'filter': 'x'}, {'preset': 'linux-clang'},
                       {'test': 'y_test'}, {'expect': 'survives'}, {'timeout': 5},
                       {'file': 'lib/src/y.c'}, {'cmd': 'true'}):
            self.assertFalse(self.is_proven(dict(ENTRY, **change)), change)
        self.assertTrue(self.is_proven(dict(ENTRY, why='reworded', preset='linux-gcc')))
        self.assertFalse(self.is_proven(timeout=9))
        for value in ('b', None):
            Fake.value = value
            self.assertFalse(self.is_proven())

    def test_two_results_at_one_code_are_never_a_proof_there(self):
        self.run_of('survived')
        self.run_of('killed')
        self.assertFalse(self.is_proven())
        self.run_of('killed')
        self.assertFalse(self.is_proven())
        Fake.value = 'b'
        self.run_of('killed')
        self.assertTrue(self.is_proven())
        self.run_of('killed', 'survived')  # in one run (two specs hold the entry)
        self.assertFalse(self.is_proven())

    def test_a_stopped_run_records_nothing_and_drops_what_it_ran(self):
        self.run_of('killed', stopped=True)
        self.assertFalse(self.is_proven())
        self.run_of('killed')
        self.run_of(unfinished=True, stopped=True)
        self.assertFalse(self.is_proven())
        self.run_of('killed')
        self.run_of(stopped=True)  # stopped before its turn
        self.assertTrue(self.is_proven())

    def test_a_file_changed_during_the_run_records_nothing(self):
        self.run_of('killed', after='b')
        self.assertFalse(self.is_proven())
        Fake.value = 'a'
        self.assertFalse(self.is_proven())

    def test_what_cannot_be_read_is_not_recorded(self):
        Fake.value = None
        self.run_of('killed')
        Fake.value = 'a'
        self.assertFalse(self.is_proven())

    def test_a_damaged_or_older_file_is_no_proof(self):
        self.run_of('killed')
        path = Path(proven.path_of(self.tree.save))
        good = path.read_text()
        for text in ('{', '[]', good.replace('"version": 1', '"version": 0')):
            path.write_text(text)
            self.assertFalse(self.is_proven(), text[:20])
        self.run_of('killed')
        self.assertTrue(self.is_proven())
        self.assertEqual(os.listdir(self.tree.save), ['proven.json'])  # no temporary file


class CommandLine(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = d.name
        for f in ('mutate.py', 'cmake_tests.py', 'size/size_check.py'):
            write(self.root, {'tools/' + f: (TOOLS / f).read_text()})
        shutil.copytree(TOOLS / 'mutate', Path(self.root, 'tools', 'mutate'),
                        ignore=shutil.ignore_patterns('__pycache__'))
        kill = 'grep -q "X = 1" x.txt'
        write(self.root, {
            '.gitignore': 'build/\n__pycache__/\n', 'x.txt': 'X = 1\nY = 1\n', 'z.txt': 'Z\n',
            'one_mutations.json': json.dumps([
                {'file': 'x.txt', 'from': 'X = 1', 'to': 'X = 2', 'cmd': kill},
                {'file': 'x.txt', 'from': 'Y = 1', 'to': 'Y = 2', 'cmd': kill,
                 'expect': 'survives', 'why': 'survives: not read'}])})
        git(self.root, 'init', '-q')
        git(self.root, 'add', '-A')
        self.env = {k: v for k, v in os.environ.items()
                    if k not in ('VTR_MUTATE_SAVE', 'PYTHONDONTWRITEBYTECODE')}

    def tool(self, *args):
        p = subprocess.run([sys.executable, 'tools/mutate.py', '--spec', 'one_mutations.json',
                            *args], cwd=self.root, env=self.env, capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        return p.stdout

    def test_a_second_run_skips_what_the_first_proved(self):
        p = self.tool('--skip-proven')
        self.assertTrue(p.endswith('\nmutate: 1 of 2 killed, 1 expected survivor(s)\n'), p)
        p = self.tool('--skip-proven')
        self.assertIn('mutate: one_mutations.json: 2 of 2 selected entries are proven at this '
                      'code\n', p)
        self.assertTrue(p.endswith('\nmutate: 0 of 0 killed; 2 not run, proven at this code\n'),
                        p)
        self.assertEqual(self.tool('--skip-proven', '--indices'), 'one_mutations.json: none\n')
        self.assertTrue(self.tool().endswith(  # never without the option
            '\nmutate: 1 of 2 killed, 1 expected survivor(s)\n'))
        write(self.root, {'z.txt': 'changed\n'})
        p = self.tool('--skip-proven')
        self.assertTrue(p.endswith('\nmutate: 1 of 2 killed, 1 expected survivor(s)\n'), p)

    def test_a_run_without_its_baseline_proves_nothing(self):
        self.tool('--no-baseline')
        self.assertNotIn('proven at this code', self.tool('--skip-proven'))

    def test_a_stopped_run_proves_nothing(self):
        kill = 'grep -q "X = 1" x.txt'
        write(self.root, {'one_mutations.json': json.dumps([
            {'file': 'x.txt', 'from': 'X = 1', 'to': 'X = 2', 'cmd': kill},
            {'file': 'x.txt', 'from': 'Y = 1', 'to': 'Y = 2',
             'cmd': 'grep -q "Y = 1" x.txt || sleep 60'}])})
        p = subprocess.Popen([sys.executable, 'tools/mutate.py', '--spec', 'one_mutations.json'],
                             cwd=self.root, env=self.env, stdout=subprocess.PIPE, text=True)
        self.addCleanup(p.stdout.close)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        for line in p.stdout:
            if line.startswith('[killed]'):
                break
        time.sleep(0.5)
        p.send_signal(signal.SIGTERM)
        self.assertIn('stopped by SIGTERM: 1 of 2 entries have a verdict', p.stdout.read())
        self.assertNotIn('proven at this code', self.tool('--skip-proven', '--only', '0'))


if __name__ == '__main__':
    unittest.main()
