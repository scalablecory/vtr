"""tools/mutate/proven.py: which changes void a recorded verdict, on a small CMake project the
test builds, one change at a time; which verdicts are recorded; and `--skip-proven` on the
command line, with the tool copied into a repository of the test's own."""
import importlib
import importlib.util
import json
import os
from pathlib import Path
import re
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
unproven = load('unproven')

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
        for path in ('other/file.txt', 'lib/README.md'):
            self.assertFalse(self.changed(path, test='script'), path)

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

    def test_a_proof_holds_in_a_tree_where_a_stopped_build_left_no_object(self):
        tree = apply.Tree(self.root)
        p = proven.Proofs(tree, 'linux-gcc')
        p.baseline([ENTRY])
        p.start(ENTRY)
        p.verdict(ENTRY, 'killed')
        self.addCleanup(shutil.rmtree, tree.save)
        lib = Path(self.build, 'lib')
        gone = [lib / 'CMakeFiles/x.dir/src/x.c.o', lib / 'x_test']
        for path in gone:
            path.rename(str(path) + '.kept')
        try:
            p.save()
            again = proven.Proofs(tree, 'linux-gcc')
            self.assertEqual(again.proven([ENTRY]), {id(ENTRY)})
            header = Path(self.root, 'lib/include/x.h')  # only ninja's list names it
            text = header.read_text()
            header.write_text(text + '\n')
            try:
                self.assertEqual(again.proven([ENTRY]), set())
            finally:
                header.write_text(text)
            again.reads.clear()
            self.assertEqual(again.proven([ENTRY]), set())
        finally:
            for path in gone:
                Path(str(path) + '.kept').rename(path)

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

    def __init__(self, root, reads=None):
        self.at, self.found = Fake.value, {}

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

    def run_of(self, *verdicts, entry=ENTRY, after=None, unfinished=False):
        p = self.proofs()
        p.baseline([entry])
        for v in verdicts:
            p.start(entry)
            p.verdict(entry, v)
        if unfinished:
            p.start(entry)
        if after:
            Fake.value = after
        p.save()
        return p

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

    def test_an_entry_running_at_the_stop_loses_its_proof_and_a_later_one_does_not(self):
        self.run_of('killed')
        self.run_of(unfinished=True)
        self.assertFalse(self.is_proven())
        self.run_of('killed', unfinished=True)  # two specs hold it; the second was running
        self.assertFalse(self.is_proven())
        self.run_of('killed')
        self.run_of()  # stopped before its turn
        self.assertTrue(self.is_proven())

    def verdict_kept(self):
        """What a gate finds when the run's own file of verdicts is gone."""
        named = unproven.Named([dict(ENTRY)], self.tree.root)
        return unproven.last_verdicts(named, [0], self.tree).get(0)

    def test_a_file_changed_during_the_run_is_no_proof_but_the_entry_ran(self):
        self.assertIsNone(self.verdict_kept())
        self.assertIsNone(self.run_of('killed').told())
        p = self.run_of('killed', after='b')
        self.assertEqual((p.kept(), p.told()[:52]), (
            0, 'mutate: [note] 1 of 1 verdicts are of no one code: w'))
        for value in 'ba':
            Fake.value = value
            self.assertFalse(self.is_proven())
        self.assertEqual(self.verdict_kept(), 'killed')
        self.assertIsNone(self.run_of('survived', after='b').told())
        self.assertEqual(self.verdict_kept(), 'survived')
        Fake.value = 'a'
        self.run_of('killed', unfinished=True, after='b')
        self.assertIsNone(self.verdict_kept())

    def test_what_cannot_be_read_is_no_proof_but_the_entry_ran(self):
        Fake.value = None
        self.run_of('killed')
        self.assertFalse(self.is_proven())
        Fake.value = 'a'
        self.assertFalse(self.is_proven())
        self.assertEqual(self.verdict_kept(), 'killed')

    def test_a_damaged_or_older_file_is_no_proof(self):
        self.run_of('killed')
        path = Path(proven.path_of(self.tree.save))
        good = path.read_text()
        for text in ('{', '[]', good.replace('"version": 2', '"version": 1')):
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
        for f in ('mutate.py', 'cmake_tests.py', 'cmake_kept.py', 'merge_base.py', 'once.py',
                  'size/size_check.py'):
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

    def limited(self, entries):
        """The tool stops after a second of a clock that only the oracles move, so that a
        loaded machine changes nothing; `entries`: (key in y.txt, seconds that its oracle
        takes on the unmodified file, on the mutant), and whether the mutant is killed."""
        clock = Path(self.enterContext(tempfile.TemporaryDirectory()), 'clock')
        clock.write_text('0\n')  # outside the repository: no proof covers it
        cli = Path(self.root, 'tools/mutate/cli.py')
        text = cli.read_text()
        self.assertEqual(text.count('\nSTOP_AFTER = YES_OVER\n'), 1)
        self.assertGreater(text.count('time.monotonic()'), 1)
        cli.write_text(text.replace('time.monotonic()', 'oracle_time()').replace(
            '\nSTOP_AFTER = YES_OVER\n', '\nSTOP_AFTER = 1\n\n\ndef oracle_time():\n'
            '    with open(%r) as f:\n        return sum(map(float, f))\n' % str(clock)))
        write(self.root, {
            'y.txt': ''.join('%s = 1\n' % k for k, *_ in entries),
            'one_mutations.json': json.dumps([
                {'file': 'y.txt', 'from': k + ' = 1', 'to': k + ' = 2',
                 'cmd': 'take() { echo $1 >> %s; }; '
                        'if grep -q "%s = 1" y.txt; then take %s; else take %s; %s; fi'
                        % (clock, k, good, bad, 'false' if killed else 'true')}
                for k, good, bad, killed in entries])})

    def run_limited(self, *args):
        """(exit status, the entries with a verdict, the lines after the summary's)."""
        p = subprocess.run([sys.executable, 'tools/mutate.py', *args], cwd=self.root,
                           env=self.env, capture_output=True, text=True)
        lines = p.stdout.splitlines()
        end = max(i for i, l in enumerate(lines) if re.match(r'mutate: \d+ of \d+ killed', l))
        return p.returncode, [l.split()[1] for l in lines if l.startswith(
            ('[killed]', '[SURVIVED]'))], lines[end + 1:]

    def test_a_run_over_the_limit_stops_after_an_entry_and_says_how_to_go_on(self):
        self.limited([('A', 0, 0, True), ('B', 0, 1.1, True), ('C', 0, 0, True),
                      ('D', 0, 0, True)])
        spec = ('--spec', 'one_mutations.json')
        status, ran, end = self.run_limited(*spec)
        self.assertEqual((status, ran), (3, ['#0', '#1']))  # the slow one was not cut
        self.assertEqual(len(end), 2, end)
        self.assertRegex(end[0], r'^mutate: stopped after \d s, over the limit without --yes: '
                                 r'2 of 4 entries have a verdict, 2 left$')
        self.assertEqual(end[1], 'mutate: continue with: tools/mutate.py --spec '
                                 'one_mutations.json --skip-proven')
        self.assertEqual(self.run_limited(*end[1].split()[4:]), (0, ['#2', '#3'], []))
        self.assertEqual(self.run_limited(*spec, '--yes'), (0, ['#0', '#1', '#2', '#3'], []))

    def test_entries_whose_oracle_skips_here_are_not_counted_as_left(self):
        self.limited([('S', '0; echo "SKIP""PED"; exit 1', 0, True), ('A', 0, 1.1, True),
                      ('B', 0, 0, True)])
        status, ran, end = self.run_limited('--spec', 'one_mutations.json')
        self.assertEqual((status, ran), (3, ['#1']))
        self.assertTrue(end[0].endswith('1 of 2 entries have a verdict, 1 left'), end)

    def test_a_stopped_run_appends_what_it_killed_and_the_next_one_the_rest(self):
        self.limited([('A', 0, 0, True), ('B', 0, 1.1, True), ('C', 0, 0, True)])
        path = Path(self.root, 'one_mutations.json')
        proposed = [dict(m, why=m['from']) for m in json.loads(path.read_text())]
        path.write_text(json.dumps(proposed))
        kept = Path(self.root, 'kept_mutations.json')
        status, _, end = self.run_limited('--spec', path.name, '--append-to', kept.name)
        self.assertEqual((status, json.loads(kept.read_text())), (3, proposed[:2]))
        status, ran, _ = self.run_limited(*end[1].split()[4:])
        self.assertEqual((status, ran), (0, ['#2']))
        self.assertEqual(json.loads(kept.read_text()), proposed)
        # What an earlier run proved is appended too, though nothing runs.
        kept.unlink()
        status, ran, _ = self.run_limited(*end[1].split()[4:])
        self.assertEqual((status, ran), (0, []))
        self.assertEqual(json.loads(kept.read_text()), proposed)

    def test_over_the_limit_with_a_verdict_that_is_no_proof_or_with_none(self):
        spec = ('--spec', 'one_mutations.json', '--skip-proven')
        self.limited([('A', 0, 0, True), ('B', 0, 1.1, False), ('C', 0, 0, True)])
        status, ran, end = self.run_limited(*spec)
        self.assertEqual((status, ran), (3, ['#0', '#1']))
        self.assertTrue(end[0].endswith(', 1 left; 1 verdict(s) are no proof and run again'),
                        end)
        self.assertEqual(end[1], 'mutate: continue with: tools/mutate.py ' + ' '.join(spec))

    def test_baselines_over_the_limit_need_yes(self):
        self.limited([('A', 1.1, 0, True), ('B', '0; touch b-ran', 0, True)])
        status, ran, end = self.run_limited('--spec', 'one_mutations.json')
        self.assertEqual((status, ran, len(end)), (3, [], 1))
        self.assertFalse(Path(self.root, 'b-ran').exists())
        self.assertTrue(end[0].endswith('0 of 2 entries have a verdict, 2 left; none is '
                                        'proven, so --yes is needed to get further'), end)

    def test_after_a_stop_only_the_entries_without_a_verdict_run(self):
        # The third waits for a file outside the repository, which no proof covers.
        go = Path(self.enterContext(tempfile.TemporaryDirectory()), 'go')
        slow = 'grep -q "C = 1" y.txt || { test -e %s || sleep 60; false; }' % go
        write(self.root, {'y.txt': 'A = 1\nB = 1\nC = 1\nD = 1\n', 'one_mutations.json':
                          json.dumps([{'file': 'y.txt', 'from': k + ' = 1', 'to': k + ' = 2',
                                       'cmd': slow if k == 'C' else
                                       'grep -q "%s = 1" y.txt' % k, 'why': k} for k in 'ABCD'])})
        p = subprocess.Popen([sys.executable, 'tools/mutate.py', '--spec', 'one_mutations.json',
                              '--append-to', 'kept_mutations.json'],
                             cwd=self.root, env=self.env, stdout=subprocess.PIPE, text=True)
        self.addCleanup(p.stdout.close)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        for line in p.stdout:
            if line.startswith('[killed] #1'):
                break
        end = time.monotonic() + 10
        while 'C = 2' not in Path(self.root, 'y.txt').read_text():
            self.assertLess(time.monotonic(), end, 'the third entry never ran')
            time.sleep(0.02)
        p.send_signal(signal.SIGTERM)
        end = p.stdout.read().splitlines()[-2:]
        self.assertIn('stopped by SIGTERM: 2 of 4 entries have a verdict', end[0])
        self.assertEqual(end[1], 'mutate: continue with: tools/mutate.py --spec '
                         'one_mutations.json --append-to kept_mutations.json --skip-proven')
        self.assertEqual([m['why'] for m in json.loads(
            Path(self.root, 'kept_mutations.json').read_text())], ['A', 'B'])
        go.write_text('')
        out = self.tool('--skip-proven')
        self.assertEqual([l.split()[1] for l in out.splitlines() if l.startswith('[killed]')],
                         ['#2', '#3'])
        self.assertTrue(out.endswith('\nmutate: 2 of 2 killed; 2 not run, proven at this '
                                     'code\n'), out)


if __name__ == '__main__':
    unittest.main()
