"""tools/ci/history/: the record of runs (record.py, store.py), the fingerprints over a
fixture tree with a hand-written build.ninja (fingerprint.py, graph.py, pydeps.py), the
scoring (score.py), the packing (pack.py), the sample's choice, stop and verdicts, the
statistics and the import (history.py, importer.py). Every store is a temporary file and
every tree a fixture; check.py, run.py and mutate.py are called through their recording
paths. Mutations: tools/tests/history_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time
import types
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import done  # noqa: E402
from ci.history import fingerprint, graph, history, importer, pack, record  # noqa: E402
from ci.history import sampler, score, snapshot, store  # noqa: E402

assert Path(history.__file__).resolve() == ROOT / 'tools/ci/history/history.py'

DAY = 86400.0
NOW = 1_800_000_000.0


def git(root, *args):
    subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args], cwd=root,
                   check=True, capture_output=True)


def write(root, rel, text):
    p = Path(root) / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text)


def run_py():
    """tools/ci/run.py, as a module."""
    import importlib.util
    spec = importlib.util.spec_from_file_location('history_run_subject', ROOT / 'tools/ci/run.py')
    run = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(run)
    return run


BUILD_NINJA = """\
include rules.ninja
build obj/a.o: CXX ../../lib/a/src/a.cpp || order_only_thing
  FLAGS = -O2
  DEP_FILE = obj/a.o.d
build obj/b.o: CXX ../../lib/b/src/b.cpp
  FLAGS = -O2
  DEP_FILE = obj/b.o.d
build bin/a_test: LINK obj/a.o
build a_test: phony bin/a_test
build bin/b_test: LINK obj/b.o | ../../lib/b/link$ script.ld
build b_test: phony bin/b_test
"""
RULES_NINJA = """\
rule CXX
  depfile = $DEP_FILE
  command = g++ $FLAGS -MD -MF $DEP_FILE -o $out -c $in
rule LINK
  command = g++ -o $out $in
"""


class Fixture:
    """A git checkout with two components, a script test and a build tree's ninja files.
    a.o has a deps record (its header and a system one), b.o none: b_test is coarse."""

    def __init__(self, d):
        self.root = os.path.realpath(d)
        r = self.root
        for rel, text in {
                'lib/a/CMakeLists.txt': 'a\n', 'lib/a/include/a.hpp': 'int a();\n',
                'lib/a/include/a_more.hpp': 'more\n',
                'lib/a/src/a.cpp': '#include "a.hpp"\n', 'lib/a/tests/data.txt': 'data\n',
                'lib/a/README.md': 'not read\n',
                'lib/b/CMakeLists.txt': 'b\n', 'lib/b/include/b.hpp': 'int b();\n',
                'lib/b/src/b.cpp': 'b\n', 'lib/b/link script.ld': 'ld\n',
                'lib/c/CMakeLists.txt': 'c\n',
                'lib/c/c_test.py': 'import helper\nprint(1)\n', 'tools/helper.py': 'X = 1\n',
                'tools/other.py': 'Y = 2\n',
                'tools/tests/test_x.py': 'import x\n', 'tools/x.py': 'Z = 3\n',
                'unrelated.txt': 'u\n'}.items():
            write(r, rel, text)
        write(r, '.gitignore', 'build/\n')
        git(r, 'init', '-q')
        git(r, 'add', '-A')
        git(r, 'commit', '-qm', 'one')
        self.build = os.path.join(r, 'build', 'linux-gcc')
        write(self.build, 'build.ninja', BUILD_NINJA)
        write(self.build, 'rules.ninja', RULES_NINJA)
        self.deps = {'obj/a.o': ['../../lib/a/src/a.cpp', '../../lib/a/include/a.hpp',
                                 '/usr/include/stdio.h']}
        b = self.build
        self.listing = {
            'backtraceGraph': {'nodes': [{'file': 0}, {'file': 1}, {'file': 2}],
                               'files': [os.path.join(r, 'lib/a/CMakeLists.txt'),
                                         os.path.join(r, 'lib/b/CMakeLists.txt'),
                                         os.path.join(r, 'lib/c/CMakeLists.txt')]},
            'tests': [
                {'name': 'a_test', 'command': [os.path.join(b, 'bin/a_test')], 'backtrace': 0,
                 'properties': [{'name': 'LABELS', 'value': ['build-target:a_test']}]},
                {'name': 'b_test', 'command': [os.path.join(b, 'bin/b_test')], 'backtrace': 1,
                 'properties': [{'name': 'LABELS', 'value': ['build-target:b_test']}]},
                {'name': 'c_test', 'command': ['/usr/bin/python3',
                                               os.path.join(r, 'lib/c/c_test.py')],
                 'backtrace': 2,
                 'properties': [{'name': 'LABELS', 'value': ['build-nothing']}]}]}

    def state(self):
        st = fingerprint.State(self.root)
        st.tests['linux-gcc'] = fingerprint.Tests(
            self.root, 'linux-gcc', st.files, st.imports, data=self.listing,
            make_graph=lambda: graph.Graph(self.root, self.build, deps=self.deps))
        return st

    def fps(self):
        st = self.state()
        return {n: st.ctest('linux-gcc', n, st.current) for n in ('a_test', 'b_test', 'c_test')}


class TempStore(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.db_path = os.path.join(self.tmp.name, 'h.db')
        self.env = patch.dict(os.environ, {'VTR_HISTORY_DB': self.db_path,
                                           'VTR_HISTORY': '', 'VTR_HISTORY_SOURCE': ''})
        self.env.start()
        record._recorders.clear()
        record._warned.clear()

    def tearDown(self):
        self.env.stop()
        record._recorders.clear()
        record._warned.clear()
        self.tmp.cleanup()

    def rows(self):
        return store.results(store.connect(self.db_path))


# ---- the record

class RecordTest(TempStore):
    def setUp(self):
        super().setUp()
        self.tree = os.path.join(self.tmp.name, 'tree')  # a fixture checkout, a dirty .md
        write(self.tree, 'README.md', 'one\n')
        git(self.tree, 'init', '-q')
        git(self.tree, 'add', '-A')
        git(self.tree, 'commit', '-qm', 'one')
        write(self.tree, 'README.md', 'two\n')

    def test_a_check_result_is_recorded_with_its_tree(self):
        record.from_check(self.tree, 'linux-gcc', 'x_test', 'ok', 0, '', 1.25)
        [r] = self.rows()
        self.assertEqual((r['kind'], r['item'], r['outcome'], r['seconds'], r['source']),
                         ('ctest', 'linux-gcc x_test', 'passed', 1.25, 'check.py'))
        self.assertTrue(r['commit_id'] and r['snapshot'])
        self.assertEqual(r['worktree'], self.tree)

    def test_outcomes_of_check_s_words(self):
        table = [('ok', 0, '', 'passed'), ('skip', 0, '', 'skipped'),
                 ('fail', 1, 'CHECK failed', 'failed'), ('fail', 124, '', 'timeout'),
                 ('fail', 8, '1/1 Test #1: t ***Timeout 3.0 sec', 'timeout'),
                 ('fail', 134, '', 'crashed'), ('fail', -11, '', 'crashed'),
                 ('fail', 8, 'Subprocess aborted***Exception: 0.1 sec', 'crashed')]
        for got, st, out, want in table:
            self.assertEqual(record.check_outcome(got, st, out), want, (got, st, out))

    def test_the_source_variable_names_who_records(self):
        os.environ['VTR_HISTORY_SOURCE'] = 'sample'
        record.from_check(self.tree, 'linux-gcc', 'x_test', 'fail', 1, '', 1)
        self.assertEqual(self.rows()[0]['source'], 'sample')

    def test_nothing_is_recorded_under_a_mutant_s_oracle(self):
        os.environ['VTR_HISTORY'] = '0'
        record.from_check(self.tree, 'linux-gcc', 'x_test', 'ok', 0, '', 1)
        self.assertFalse(os.path.exists(self.db_path))

    def test_a_unit_test_records_nothing_without_a_store_of_its_own(self):
        del os.environ['VTR_HISTORY_DB']
        self.assertFalse(record.enabled())
        os.environ['VTR_HISTORY_DB'] = self.db_path
        self.assertTrue(record.enabled())

    def test_a_broken_store_is_warned_about_and_the_run_goes_on(self):
        for broken in ('dir', 'garbage'):
            record._recorders.clear()
            record._warned.clear()
            path = os.path.join(self.tmp.name, broken)
            if broken == 'dir':
                os.mkdir(path)
            else:
                Path(path).write_bytes(b'this is not a database' * 100)
            os.environ['VTR_HISTORY_DB'] = path
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                record.from_check(self.tree, 'linux-gcc', 'x_test', 'ok', 0, '', 1)
                record.from_check(self.tree, 'linux-gcc', 'y_test', 'ok', 0, '', 1)
                # Another recorder of the process (run.py's) says it no more.
                record.from_ctest_output(self.tree, 'linux-gcc',
                                         '  1/1 Test  #1: a ....   Passed    0.29 sec\n')
            self.assertEqual(err.getvalue().count('history: not recorded'), 1, broken)

    def test_a_locked_store_is_skipped_after_its_wait(self):
        db = store.connect(self.db_path)
        db.execute('BEGIN IMMEDIATE')
        err = io.StringIO()
        try:
            with patch.object(store, 'BUSY', 0.2), contextlib.redirect_stderr(err):
                record.from_check(self.tree, 'linux-gcc', 'x_test', 'ok', 0, '', 1)
        finally:
            db.execute('ROLLBACK')
        self.assertIn('history: not recorded', err.getvalue())
        self.assertIn('locked', err.getvalue())
        record._recorders.clear()
        record.from_check(self.tree, 'linux-gcc', 'x_test', 'ok', 0, '', 1)
        self.assertEqual(len(self.rows()), 1)  # the control: unlocked, it records

    def test_the_store_is_in_wal_mode_under_git_s_common_dir(self):
        store.connect(self.db_path)
        mode = sqlite3.connect(self.db_path).execute('PRAGMA journal_mode').fetchone()[0]
        self.assertEqual(mode, 'wal')
        del os.environ['VTR_HISTORY_DB']
        common = subprocess.run(['git', 'rev-parse', '--path-format=absolute',
                                 '--git-common-dir'], cwd=ROOT, capture_output=True,
                                text=True).stdout.strip()
        self.assertEqual(store.default_path(str(ROOT)),
                         os.path.join(common, 'vtr-history', 'history.db'))
        self.assertEqual(store.common_dir(str(ROOT)), common)

    def test_an_older_store_gains_the_tables_and_a_newer_one_is_refused(self):
        old = store.connect(self.db_path)  # as version 1 made it: no `seen`
        with store.Write(old):
            store.add_results(old, [dict(kind='ctest', item='kept', outcome='passed', at=1.0,
                                         source='check.py')])
        old.execute('DROP TABLE seen')
        old.execute('PRAGMA user_version=1')
        old.close()
        db = store.connect(self.db_path)
        self.assertEqual(db.execute('SELECT item FROM results').fetchall(), [('kept',)])
        self.assertEqual(db.execute('SELECT count(*) FROM seen').fetchone(), (0,))
        self.assertEqual(db.execute('PRAGMA user_version').fetchone(), (store.VERSION,))
        db.execute('PRAGMA user_version=%d' % (store.VERSION + 1))
        db.close()
        with self.assertRaisesRegex(store.Broken, 'this tool knows %d' % store.VERSION):
            store.connect(self.db_path)

    def test_ctest_output_and_junit_are_read_case_by_case(self):
        out = ('  1/4 Test  #1: a_test .........   Passed    0.29 sec\n'
               '  2/4 Test  #2: b_test .........***Failed    1.50 sec\n'
               '  3/4 Test  #3: c_test .........***Timeout  60.00 sec\n'
               '  4/4 Test  #4: d_test .........***Skipped   0.01 sec\n')
        self.assertEqual(record.ctest_cases(out), [
            ('a_test', 'passed', 0.29), ('b_test', 'failed', 1.5),
            ('c_test', 'timeout', 60.0), ('d_test', 'skipped', 0.01)])
        junit = os.path.join(self.tmp.name, 'j.xml')
        Path(junit).write_text(
            '<testsuite><testcase name="a" time="0.5" status="run"/>'
            '<testcase name="b" time="2" status="fail"><failure message="Failed"/></testcase>'
            '<testcase name="c" time="9" status="fail"><failure message="Timeout"/>'
            '</testcase><testcase name="d" status="notrun"><skipped/></testcase>'
            '</testsuite>')
        record.from_junit(self.tree, 'linux-gcc', junit, pending=['a', 'b', 'c', 'd', 'e'],
                          stopped=['c'])
        got = {r['name']: r['outcome'] for r in self.rows()}
        self.assertEqual(got, {'a': 'passed', 'b': 'failed', 'c': 'notrun', 'd': 'skipped',
                               'e': 'notrun'})

    def test_check_py_records_through_its_result_path(self):
        import check
        args = types.SimpleNamespace(filter=None, show=None)
        Path(self.tmp.name, 'l.log').write_text('boom\n')  # a failure's log is kept beside it
        with contextlib.redirect_stdout(io.StringIO()), patch.object(check, 'ROOT', self.tree):
            check.tell_test(args, 'linux-gcc', 'x_test', (0, 'all good\n', 0.5, '/n', None))
            check.tell_test(args, 'linux-gcc', 'y_test', (1, 'boom\n', 0.5,
                                                           os.path.join(self.tmp.name,
                                                                        'l.log'),
                                                           None))
            # A FILTER's run is part of a test's: not its result.
            check.tell_test(types.SimpleNamespace(filter='case', show=None), 'linux-gcc',
                            'z_test', (0, '', 0.5, '/n', None))
        self.assertEqual({r['name']: r['outcome'] for r in self.rows()},
                         {'x_test': 'passed', 'y_test': 'failed'})

    def test_run_py_s_ctest_records_what_ctest_printed(self):
        run = run_py()
        out = ('  1/2 Test  #1: a_test .....   Passed    0.29 sec\n'
               '  2/2 Test  #2: b_test .....***Failed    1.50 sec\n'
               'The following tests FAILED:\n\t  2 - b_test (Failed)\n')
        with patch.object(run, 'ctest_streamed', lambda cmd: (8, out)), \
                patch.object(run, 'ROOT', self.tree):
            self.assertEqual(run.run_selected('linux-gcc', [], []), 8)
        self.assertEqual({r['name']: (r['outcome'], r['source']) for r in self.rows()},
                         {'a_test': ('passed', 'run.py'), 'b_test': ('failed', 'run.py')})

    def test_run_py_s_ctest_records_the_cases_that_skipped(self):
        run = run_py()

        def ctest(cmd):
            Path(cmd[cmd.index('--output-junit') + 1]).write_text(
                '<testsuite><testcase name="a_test" time="0.5" status="run"><system-out>'
                '2 test(s), 0 failed, 1 skipped</system-out></testcase></testsuite>')
            return 0, '  1/1 Test  #1: a_test .....   Passed    0.50 sec\n'
        with patch.object(run, 'ctest_streamed', ctest), patch.object(run, 'ROOT', self.tree):
            self.assertEqual(run.run_selected('linux-gcc', [], []), 0)
        self.assertEqual([(r['name'], r['outcome']) for r in self.rows()],
                         [('a_test', 'skipped')])

    def test_mutate_s_book_gives_each_verdict_with_its_proof(self):
        from mutate import apply, verdicts
        tree = apply.Tree(str(ROOT), os.path.join(self.tmp.name, 'save'))
        m = {'file': 'tools/x.py', 'from': 'a', 'to': 'b', 'cmd': 'true'}
        book = verdicts.Book(tree, ['--spec', 's'], 'linux-gcc', None,
                             {id(m): ('tools/tests/s_mutations.json', 3)}, [m])
        book.history = record.Mutations(self.tree, 'linux-gcc', lambda e: 'KEY',
                                        lambda e: 'DIGEST')
        book.add(m, 'survived', 'why', 1.5, 'output')
        book.close()
        [r] = self.rows()
        self.assertEqual((r['kind'], r['item'], r['outcome'], r['seconds'], r['proven'],
                          r['source']), ('mutation', 'KEY', 'survived', 1.5, 'DIGEST',
                                         'mutate'))
        spec, entry = sqlite3.connect(self.db_path).execute(
            'SELECT spec, entry FROM entries').fetchone()
        self.assertEqual((spec, json.loads(entry)), ('tools/tests/s_mutations.json', m))

    def test_mutate_s_oracles_run_without_recording(self):
        from mutate import oracle
        self.assertEqual(oracle.oracle_env()['VTR_HISTORY'], '0')


class OneStoreForAll(TempStore):
    """Two checkouts, `here` and `there`, over one store, and what `check.py done` counts as
    passed in each."""

    def setUp(self):
        super().setUp()
        self.here, self.there = (Fixture(self.tree(n)) for n in ('here', 'there'))
        listings = {f.build: f.listing for f in (self.here, self.there)}
        listed = patch.object(fingerprint, 'listing', listings.get)
        listed.start()
        self.addCleanup(listed.stop)

    def tree(self, name):
        path = os.path.join(self.tmp.name, name)
        os.mkdir(path)
        return path

    def passes(self, f, name='a_test'):
        record._recorders.clear()  # a process of its own
        record.from_check(f.root, None, None, None, None, None, None)
        record.from_check(f.root, 'linux-gcc', None, True, None, None, None)
        record.from_check(f.root, 'linux-gcc', name, 'ok', 0, '', 1.0)

    def counted(self, f, name='a_test'):
        db = store.connect(self.db_path)
        items = history.History(f.root, db, specs=[]).load(('ctest',))
        [it] = [it for it in items if it.name == name]
        return done.at_inputs(db).get((it.key, it.current)) in store.GOOD

    def flags(self, f, flags):
        """What a changed CMakeLists.txt gives the objects."""
        write(f.build, 'build.ninja', BUILD_NINJA.replace('-O2', flags))

    def test_a_pass_with_other_flags_in_another_checkout_is_none_here(self):
        self.flags(self.there, '-O2 -DMORE')
        self.passes(self.there)
        self.assertFalse(self.counted(self.here))  # never run here
        self.assertTrue(self.counted(self.there))
        self.passes(self.here)
        self.assertTrue(self.counted(self.here))
        self.assertTrue(self.counted(self.there))  # whoever asked in between

    def test_a_pass_at_the_same_inputs_in_another_checkout_is_one_here(self):
        self.passes(self.there)
        self.assertTrue(self.counted(self.here))
        write(self.here.root, 'lib/a/src/a.cpp', 'changed\n')
        self.assertFalse(self.counted(self.here))

    def test_a_pass_before_the_flags_changed_is_none(self):
        self.passes(self.here)
        self.flags(self.here, '-O2 -DMORE')
        self.assertFalse(self.counted(self.here))

    def test_a_file_changed_while_the_test_ran_is_not_what_passed(self):
        record.from_check(self.here.root, None, None, None, None, None, None)
        record.recorder(self.here.root, 'check.py').thread.join()
        write(self.here.root, 'lib/a/src/a.cpp', 'changed\n')
        record.from_check(self.here.root, 'linux-gcc', 'a_test', 'ok', 0, '', 1.0)
        self.assertFalse(self.counted(self.here))

    def test_run_py_reads_the_files_before_its_tests(self):
        run = run_py()

        def ctest(_cmd):
            record.recorder(self.here.root, 'run.py').thread.join()
            write(self.here.root, 'lib/a/src/a.cpp', 'changed\n')
            return 0, '  1/1 Test  #1: a_test .....   Passed    0.29 sec\n'
        with patch.object(run, 'ctest_streamed', ctest), patch.object(run, 'ROOT', self.here.root):
            self.assertEqual(run.run_selected('linux-gcc', [], []), 0)
        self.assertEqual(len(self.rows()), 1)
        self.assertFalse(self.counted(self.here))

    def test_check_py_reads_the_files_before_its_build_and_the_flags_after_it(self):
        import check
        said = []

        def build(*_):
            said.append('build')
            return True

        def ran(_args, _preset, _dir, name, *_):
            said.append(name)
            return 0
        infos = [(n, (['/x'], {'LABELS': [label]})) for n, label in (
            ('a_test', 'build-target:a'), ('c_test', 'build-nothing'))]
        with patch.object(check, 'build', build), patch.object(check, 'run_one_test', ran), \
                patch.object(check, 'planned_steps', return_value=1), \
                patch.object(check, 'tell_late'), \
                patch.object(check, 'record_result', lambda *a: said.append(a[:3])):
            for some in (infos, infos[1:]):
                args = types.SimpleNamespace(filter=None, jobs=1)
                self.assertEqual(check.run_found(args, 'linux-gcc', some, False, None), 0)
        first = None, None, None
        self.assertEqual(said, [first, 'build', ('linux-gcc', None, {'a'}), 'a_test', 'c_test',
                                first, ('linux-gcc', None, set()), 'c_test'])

    def test_a_second_build_in_one_process_is_read_again(self):
        self.passes(self.here)
        self.flags(self.here, '-O2 -DMORE')
        record.from_check(self.here.root, 'linux-gcc', None, True, None, None, None)
        record.from_check(self.here.root, 'linux-gcc', 'a_test', 'ok', 0, '', 1.0)
        self.assertEqual(len({r['fingerprint'] for r in self.rows()}), 2)
        self.assertTrue(self.counted(self.here))

    def test_what_older_tools_wrote_and_filled_in_counts_for_nothing(self):
        with patch.object(fingerprint, 'VERSION', 'fp-1'):
            self.passes(self.here)
        db = store.connect(self.db_path)
        with store.Write(db):  # and one that they have not filled in
            store.add_results(db, [dict(self.rows()[0], fingerprint=None)])
        before = [r['fingerprint'] for r in self.rows()]
        self.assertTrue(before[0])
        self.assertFalse(self.counted(self.here))
        self.assertEqual([r['fingerprint'] for r in self.rows()], before)  # theirs to fill

    def test_one_that_cannot_be_told_is_left_to_nobody(self):
        self.passes(self.here, 'unknown_test')
        with patch.object(fingerprint, 'listing', side_effect=ValueError('odd')), \
                contextlib.redirect_stderr(io.StringIO()) as err:
            self.passes(self.here)
            record.from_check(self.here.root, 'linux-gcc', 'b_test', 'ok', 0, '', 1.0)
        self.assertEqual([r['fingerprint'] for r in self.rows()], ['', '', ''])
        self.assertEqual(err.getvalue().count('ValueError: odd'), 1)

    def test_a_verdict_has_the_inputs_of_its_entry(self):
        by_cmd = {'file': 'tools/x.py', 'from': 'Z = 3', 'to': 'Z = 4',
                  'cmd': 'python3 tools/tests/test_x.py'}
        by_test = {'file': 'lib/a/src/a.cpp', 'from': 'a', 'to': 'b', 'test': 'a_test'}
        log = record.Mutations(self.here.root, 'linux-gcc', lambda m: m['file'], lambda m: None)
        for m in (by_cmd, by_test):
            log.add(m, 's', 'killed', 1.0)
        st = fingerprint.State(self.here.root)
        self.assertEqual([r['fingerprint'] for r in self.rows()],
                         [st.entry(m, st.current)[0] for m in (by_cmd, by_test)])


# ---- fingerprints

class FingerprintTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.f = Fixture(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def edit(self, rel, text):
        write(self.f.root, rel, text)

    def test_a_target_s_inputs_are_its_sources_and_recorded_headers(self):
        st = self.f.state()
        paths, text, coarse = st.of('linux-gcc').inputs('a_test')
        self.assertTrue({'lib/a/src/a.cpp', 'lib/a/include/a.hpp', 'lib/a/tests/data.txt'}
                        <= paths)
        self.assertNotIn('lib/a/include/a_more.hpp', paths)  # not included: not an input
        self.assertNotIn('lib/a/README.md', paths)
        self.assertFalse(any(p.startswith('/') for p in paths))
        self.assertNotIn('order_only_thing', ' '.join(paths) + text)
        self.assertIn('FLAGS=-O2', text)
        self.assertFalse(coarse)

    def test_an_object_never_built_takes_its_component_s_headers_and_is_coarse(self):
        paths, _, coarse = self.f.state().of('linux-gcc').inputs('b_test')
        self.assertTrue(coarse)
        self.assertTrue({'lib/b/include/b.hpp', 'lib/b/src/b.cpp', 'lib/b/link script.ld'}
                        <= paths)

    def test_a_header_s_change_is_seen_before_any_build(self):
        before = self.f.fps()
        self.edit('lib/a/include/a.hpp', 'int a(int);\n')
        after = self.f.fps()
        self.assertNotEqual(before['a_test'], after['a_test'])
        self.assertEqual(before['b_test'], after['b_test'])
        self.assertEqual(before['c_test'], after['c_test'])

    def test_an_unrelated_change_changes_no_fingerprint(self):
        before = self.f.fps()
        self.edit('unrelated.txt', 'changed\n')
        self.edit('lib/a/include/a_more.hpp', 'changed\n')
        self.assertEqual(before, self.f.fps())

    def test_flags_change_the_fingerprint(self):
        before = self.f.fps()
        write(self.f.build, 'build.ninja', BUILD_NINJA.replace('FLAGS = -O2', 'FLAGS = -O3', 1))
        after = self.f.fps()
        self.assertNotEqual(before['a_test'], after['a_test'])
        self.assertEqual(before['b_test'], after['b_test'])

    def test_a_script_s_imports_are_its_inputs(self):
        before = self.f.fps()
        self.edit('tools/other.py', 'Y = 3\n')
        self.assertEqual(before, self.f.fps())
        self.edit('tools/helper.py', 'X = 2\n')
        after = self.f.fps()
        self.assertNotEqual(before['c_test'], after['c_test'])
        self.assertEqual(before['a_test'], after['a_test'])

    def test_a_module_in_a_directory_that_the_script_names_is_its_input(self):
        write(self.f.root, 'far/off/far_one.py', 'X = 1\n')
        write(self.f.root, 'lib/a/tests/own.py', 'import far_one\n')
        for how, seen in (
                ("sys.path.insert(0, os.path.join(ROOT, '..', 'far/off'))", True),
                ("sys.path[:0] = [HERE, str(ROOT / 'far' / 'off')]", True),
                ("sys.path += [ROOT + '/far/off']", True),
                ("sys.path.append('far/other')", False), ("os.path.join(ROOT, 'far/off')", False)):
            with self.subTest(how):
                self.edit('lib/a/tests/own.py', how + '\nimport far_one\n')
                self.edit('lib/c/c_test.py',
                          "sys.path.insert(0, os.path.join(HERE, '../a/tests'))\nimport own\n")
                got = self.f.state().tests['linux-gcc'].inputs('c_test')[0]
                self.assertIn('lib/a/tests/own.py', got)
                self.assertEqual('far/off/far_one.py' in got, seen)

    def test_a_dirty_and_a_deleted_file_are_in_the_snapshot(self):
        self.edit('unrelated.txt', 'dirty\n')
        os.remove(os.path.join(self.f.root, 'tools/other.py'))
        self.edit('new.txt', 'untracked\n')
        snap = snapshot.take(self.f.root)
        self.assertEqual(snap.dirty['tools/other.py'], None)
        self.assertEqual(snap.dirty['unrelated.txt'],
                         snapshot.blob_of_file(os.path.join(self.f.root, 'unrelated.txt')))
        self.assertIn('new.txt', snap.dirty)
        blobs = snapshot.Blobs(self.f.root).at(snap)
        self.assertNotIn('tools/other.py', blobs)
        self.assertIn('new.txt', blobs)

    def test_a_cmd_entry_takes_the_python_its_command_names(self):
        st = self.f.state()
        m = {'file': 'tools/x.py', 'from': 'Z = 3', 'to': 'Z = 4',
             'cmd': 'python3 -m unittest discover -s tools/tests -p test_x.py'}
        self.assertEqual(st.cmd_inputs(m['cmd']), {'tools/tests/test_x.py', 'tools/x.py'})
        before = st.entry(m, st.current)
        self.edit('tools/helper.py', 'X = 9\n')
        self.assertEqual(self.f.state().entry(m, self.f.state().current), before)
        self.edit('tools/tests/test_x.py', 'import x  # changed\n')
        self.assertNotEqual(self.f.state().entry(m, self.f.state().current), before)

    def test_a_test_entry_takes_its_test_s_fingerprint(self):
        m = {'file': 'lib/a/src/a.cpp', 'from': 'a', 'to': 'b', 'test': 'a_test'}
        st = self.f.state()
        before = st.entry(m, st.current)
        self.assertIsNotNone(before[0])
        self.edit('lib/a/include/a.hpp', 'int a(char);\n')
        self.assertNotEqual(self.f.state().entry(m, self.f.state().current)[0], before[0])
        unknown = dict(m, preset='linux-unconfigured')
        st.tests['linux-unconfigured'] = fingerprint.Tests(self.f.root, 'linux-unconfigured',
                                                           st.files, st.imports, data={})
        self.assertEqual(st.entry(unknown, st.current), (None, None))

    def test_ninja_s_escapes_and_lists(self):
        self.assertEqual(graph.unescape_split('a$ b c$:d $$e | f || g'),
                         ['a b', 'c:d', '$e', '|', 'f', '||', 'g'])
        edges, rules = graph.parse(self.f.build)
        self.assertEqual(edges['bin/b_test'].inputs, ['obj/b.o', '../../lib/b/link script.ld'])
        self.assertEqual(edges['obj/a.o'].inputs, ['../../lib/a/src/a.cpp'])
        self.assertIn('-MD', rules['CXX'])


# ---- the score

def facts(rows, current='F', now=NOW):
    full = [dict({'seconds': 1.0, 'fingerprint': 'F'}, **r) for r in rows]
    return score.Facts(full, current, now)


class ScoreTest(unittest.TestCase):
    """Each rule, alone and together, by the facts the history gives."""

    def test_each_rule_of_the_score(self):
        old = NOW - 30 * DAY
        table = [
            # rows, current fingerprint, value, rules
            ([], 'F', 8 + 1, ['never at its code', 'never ran']),
            ([{'outcome': 'passed', 'at': NOW, 'fingerprint': 'E'}], 'F', 8 + 0,
             ['never at its code', 'last ran 0.0 d ago']),
            ([{'outcome': 'passed', 'at': NOW}], None, 8 + 0,
             ['its code is not known', 'last ran 0.0 d ago']),
            ([{'outcome': 'failed', 'at': old, 'fingerprint': 'E'}], 'F', 8 + 4 + 1,
             ['never at its code', 'failed, changed since', 'last ran 30.0 d ago',
              'waited 720.0 h']),
            ([{'outcome': 'passed', 'at': old, 'fingerprint': 'F'},
              {'outcome': 'crashed', 'at': old + 1, 'fingerprint': 'E'}], 'F', 4 + 1,
             ['failed, changed since', 'last ran 30.0 d ago']),
            ([{'outcome': 'failed', 'at': old, 'fingerprint': 'F'}], 'F', 1,
             ['last ran 30.0 d ago']),  # still failing at its code: no fix to verify
            ([{'outcome': 'passed', 'at': NOW - 7 * DAY},
              {'outcome': 'failed', 'at': NOW - 7 * DAY}], 'F', 2 + 0.5,
             ['flaky', 'last ran 7.0 d ago']),
            ([{'outcome': 'killed', 'at': NOW - 7 * DAY},
              {'outcome': 'survived', 'at': NOW - 7 * DAY + 1, 'fingerprint': 'E'}], 'F',
             4 + 0.5, ['failed, changed since', 'last ran 7.0 d ago']),
            ([{'outcome': 'passed', 'at': NOW - 3.5 * DAY}], 'F', 0.25,
             ['last ran 3.5 d ago']),
            ([{'outcome': 'skipped', 'at': NOW - 14 * DAY}], 'F', 1,
             ['last ran 14.0 d ago']),  # a skip at its code is a run there
            ([{'outcome': 'notrun', 'at': NOW}], 'F', 9,
             ['never at its code', 'never ran']),
        ]
        for rows, current, value, why in table:
            got = score.score(facts(rows, current))
            self.assertAlmostEqual(got[0], value, places=3, msg=rows)
            self.assertEqual(got[1], why, rows)

    def test_settled_is_passed_at_its_code_and_not_flaky(self):
        self.assertTrue(facts([{'outcome': 'passed', 'at': NOW}]).settled)
        self.assertFalse(facts([{'outcome': 'passed', 'at': NOW, 'fingerprint': 'E'}]).settled)
        self.assertFalse(facts([{'outcome': 'failed', 'at': NOW}]).settled)
        self.assertFalse(facts([{'outcome': 'failed', 'at': NOW},
                                {'outcome': 'passed', 'at': NOW + 1}]).settled)

    def test_cheap_items_go_first_at_equal_score(self):
        f = facts([])
        ranked = score.rank([('dear', f, 100.0), ('cheap', f, 1.0)], seed=1)
        self.assertEqual([k for k, *_ in ranked], ['cheap', 'dear'])

    def test_a_dear_item_of_more_worth_goes_after_a_cheap_one_of_less(self):
        ranked = score.rank([('never', facts([]), 50.0),
                             ('old', facts([{'outcome': 'passed', 'at': NOW - 30 * DAY,
                                             'fingerprint': 'E'}]), 1.0)], seed=1)
        self.assertEqual([k for k, *_ in ranked], ['old', 'never'])

    def test_ties_rotate_with_the_seed_and_hold_for_one(self):
        f = facts([])
        items = [('k%d' % i, f, 1.0) for i in range(8)]
        orders = {tuple(k for k, *_ in score.rank(items, seed)) for seed in range(6)}
        self.assertGreater(len(orders), 1)
        self.assertEqual(score.rank(items, 3), score.rank(items, 3))
        first = {score.rank(items, seed)[0][0] for seed in range(40)}
        self.assertGreater(len(first), 4)  # each comes first for some seed

    def test_a_settled_item_ranks_by_its_age_alone(self):
        settled = facts([{'outcome': 'passed', 'at': NOW - 30 * DAY}])
        fresh = facts([{'outcome': 'passed', 'at': NOW - 1 * DAY}])
        ranked = score.rank([('fresh', fresh, 1.0), ('settled', settled, 1.0)], 1)
        self.assertEqual([k for k, *_ in ranked], ['settled', 'fresh'])
        self.assertEqual((settled.waited_hours, score.wait_factor(settled)), (0.0, 1.0))

    def test_the_wait_runs_from_the_last_run_at_any_code_or_the_first_record(self):
        changed = facts([{'outcome': 'passed', 'at': NOW - 2 * DAY, 'fingerprint': 'D'},
                         {'outcome': 'passed', 'at': NOW - DAY, 'fingerprint': 'E'}])
        self.assertEqual((changed.since, changed.waited_hours), (NOW - DAY, 24.0))
        listed = facts([{'outcome': 'notrun', 'at': NOW - 3 * DAY},
                        {'outcome': 'notrun', 'at': NOW - DAY}])
        self.assertEqual(listed.since, NOW - 3 * DAY)
        self.assertEqual(score.Facts([], 'F', NOW, seen=NOW - 3600).waited_hours, 1.0)
        self.assertEqual(score.Facts([], 'F', NOW).waited_hours, 0.0)
        self.assertAlmostEqual(score.wait_factor(changed), 1 + 24 * score.WAIT_PER_HOUR)

    def test_a_dear_pending_item_goes_first_once_it_has_waited_a_day(self):
        # A 60 s test pending for a day, a 0.1 s one pending for a minute: for every
        # seed the dear one goes first, the jitter at its most included.
        dear = facts([{'outcome': 'passed', 'at': NOW - DAY, 'fingerprint': 'E'}])
        cheap = facts([{'outcome': 'passed', 'at': NOW - 60, 'fingerprint': 'E'}])
        firsts = {score.rank([('dear', dear, 60.0), ('cheap', cheap, 0.1)], seed)[0][0]
                  for seed in range(40)}
        self.assertEqual(firsts, {'dear'})
        # The control: waited as briefly as the cheap one, it goes after it.
        brief = facts([{'outcome': 'passed', 'at': NOW - 60, 'fingerprint': 'E'}])
        self.assertEqual(score.rank([('dear', brief, 60.0), ('cheap', cheap, 0.1)], 1)[0][0],
                         'cheap')

    def test_age_grows_until_it_is_full(self):
        values = [score.score(facts([{'outcome': 'passed', 'at': NOW - d * DAY}]))[0]
                  for d in (0, 7, 14, 60)]
        self.assertEqual(values, [0.0, 0.5, 1.0, 1.0])

    def test_facts_count_runs_and_the_median(self):
        f = facts([{'outcome': 'passed', 'at': 1, 'seconds': 1.0},
                   {'outcome': 'failed', 'at': 2, 'seconds': 3.0},
                   {'outcome': 'passed', 'at': 3, 'seconds': 10.0},
                   {'outcome': 'notrun', 'at': 4, 'seconds': None}])
        self.assertEqual((f.runs, f.passes, f.failures, f.median, f.last['at']),
                         (3, 2, 1, 3.0, 3))


# ---- the packing

def packed(order, work, available, jobs=8):
    p = pack.Packer(work, jobs)
    taken = [k for k in order if p.fits(k, available)]
    return taken, [k for k in order if k not in taken], p


class PackTest(unittest.TestCase):
    def test_what_is_taken_is_predicted_to_fit_and_the_rest_is_named(self):
        work = {'a': ({'s1': 400.0}, [10.0]), 'b': ({'s2': 800.0}, [5.0]),
                'c': ({}, [30.0]), 'd': ({'s3': 4000.0}, [1.0])}
        for available in (40, 100, 200, 600):
            taken, over, p = packed(['a', 'b', 'c', 'd'], work, available)
            got = pack.dependents.ROUND + pack.predicted(taken, work, 8) if taken else 0
            self.assertLessEqual(got, available, available)
            self.assertAlmostEqual(p.used(), got)
            self.assertEqual(sorted(taken + over), ['a', 'b', 'c', 'd'])
        # The bound itself: 15 + 1.5 * (50 + 10) = 105 fits 105, not 104.9.
        self.assertEqual(packed(['a'], work, 105)[0], ['a'])
        self.assertEqual(packed(['a'], work, 104.9)[0], [])
        self.assertEqual(packed(['e'], {'e': ({}, [])}, 1000)[0], [])  # nothing to do

    def test_a_step_two_picks_share_counts_once(self):
        work = {'x': ({'shared': 800.0}, [1.0]), 'y': ({'shared': 800.0}, [1.0])}
        # Alone each is 15 + 1.5 * (100 + 1) = 166.5; both, the step once: 166.5 too.
        self.assertEqual(packed(['x', 'y'], work, 170)[0], ['x', 'y'])
        apart = {'x': ({'one': 800.0}, [1.0]), 'y': ({'two': 800.0}, [1.0])}
        self.assertEqual(packed(['x', 'y'], apart, 170)[0], ['x'])

    def test_runs_in_parallel_until_the_longest_bounds_them(self):
        # Eight 10 s runs on 8 jobs take 10 s, nine 11.25 s; one 40 s run, 40 s.
        work = {'t%d' % i: ({}, [10.0]) for i in range(9)}
        work['long'] = ({}, [40.0])
        p = pack.Packer(work, 8)
        for i in range(8):
            p.take('t%d' % i)
        self.assertAlmostEqual(p.used(), 15 + 1.5 * 10)
        self.assertAlmostEqual(p.with_('t8'), 15 + 1.5 * 11.25)
        self.assertAlmostEqual(p.with_('long'), 15 + 1.5 * 40)

    def test_the_run_time_falls_back_in_order(self):
        self.assertEqual(pack.run_seconds(3.0, 9.0, 1.0), 3.0)
        self.assertEqual(pack.run_seconds(None, 9.0, 1.0), 9.0)
        self.assertEqual(pack.run_seconds(None, None, 1.0), 1.0)
        self.assertEqual(pack.run_seconds(None, None, None), 2.0)

    def test_an_unconfigured_tree_pays_its_configure_once(self):
        tests = types.SimpleNamespace(preset='linux-x', configured=False, build_dir='/none')
        b = pack.Builds(tests)
        one, two = b.steps({'t1'}), b.steps({'t2'})
        self.assertIn('configure linux-x', one)
        self.assertEqual(set(one) & set(two), {'configure linux-x'})
        work = {'p': (one, [1.0]), 'q': (two, [1.0])}
        both = pack.predicted(['p', 'q'], work, 8)
        self.assertLess(both, pack.predicted(['p'], work, 8) + pack.predicted(['q'], work, 8))

    def test_a_configured_tree_counts_only_what_ninja_would_run(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        f = Fixture(tmp.name)
        st = f.state()
        tests = st.of('linux-gcc')
        a_cmd, link_cmd = 'g++ -O2 ... a.o', 'g++ -o bin/a_test obj/a.o'
        prices = types.SimpleNamespace(of=lambda c: 7.0)
        b = pack.Builds(tests, dirty={a_cmd}, prices=prices)
        with patch.object(pack, 'edge_commands', lambda d, edges: {
                id(e): {'obj/a.o': a_cmd, 'bin/a_test': link_cmd}.get(e.outputs[0])
                for e in edges}):
            self.assertEqual(b.steps({'a_test'}), {a_cmd: 7.0})
            self.assertEqual(b.steps({'a_test'}, cold=True), {a_cmd: 7.0, link_cmd: 7.0})


# ---- the sample and the statistics

def item(key, kind='ctest', rows=(), current='F', **kw):
    it = history.Item(key, kind, 'linux-gcc', kw.pop('name', key), **kw)
    it.current = current
    it.facts = facts(list(rows), current)
    return it


class SampleTest(TempStore):
    def history(self, work):
        h = history.History(str(ROOT), store.connect(self.db_path), state=object(),
                            specs=[], now=NOW)
        h.work = lambda items: {it.key: work[it.key] for it in items}
        return h

    def test_the_plan_takes_what_has_not_run_and_names_what_it_left(self):
        items = [item('new'), item('settled', rows=[{'outcome': 'passed', 'at': NOW}]),
                 item('huge'), item('second')]
        # new alone: 15 + 1.5 * (100 + 5) = 172.5; second alone 247.5; both 397.5, over
        # the 290 s the budget leaves; settled adds nothing to new's 172.5, in its share;
        # huge fits no sample.
        work = {'new': ({'s': 800.0}, [5.0]), 'settled': ({}, [1.0]),
                'huge': ({'big': 1e6}, [1.0]), 'second': ({'t': 1200.0}, [5.0])}
        picks, ch, w = history.plan(self.history(work), items, 300, seed=1)
        self.assertEqual(ch.picks, [('new', 'waited'), ('settled', 'settled')])
        self.assertEqual([p.key for p in picks], ['new', 'settled'])
        self.assertEqual(ch.left, {'costs more than the whole sample': 1,
                                   'did not fit beside the picks': 1})
        self.assertLessEqual(pack.dependents.ROUND + pack.predicted([p.key for p in picks], w),
                             300 - pack.dependents.STOP)

    def test_successive_samples_reach_every_item_before_any_twice(self):
        keys = ['t%d' % i for i in range(6)]
        rows = {k: [] for k in keys}
        # Each builds 75 s of steps of its own: two, 15 + 1.5 * (150 + 1), fit the 290 s a
        # 300 s budget leaves, three (354) do not.
        work = {k: ({'step ' + k: 600.0}, [1.0]) for k in keys}
        seen = []
        for n in range(4):
            items = [item(k, rows=rows[k]) for k in keys]
            picks, *_ = history.plan(self.history(work), items, 300, seed=n)
            for p in picks:
                rows[p.key].append({'outcome': 'passed', 'at': NOW + n})
            seen.append([p.key for p in picks])
        first = [k for s in seen[:3] for k in s]
        self.assertEqual(sorted(first), sorted(keys))  # each once in the first three
        self.assertEqual(len(seen[0]), 2)

    def test_the_verdicts_name_failures_and_what_did_not_run(self):
        db = store.connect(self.db_path)
        picks = [item('linux-gcc a_test', name='a_test'), item('linux-gcc b_test',
                                                               name='b_test'),
                 item('KEY', kind='mutation', name='s.json#1'), item('linux-gcc c', name='c')]
        rows = [dict(kind='ctest', item='linux-gcc a_test', outcome='passed', at=NOW + 1,
                     source='sample', seconds=1.0),
                dict(kind='ctest', item='linux-gcc b_test', outcome='crashed', at=NOW + 2,
                     source='sample'),
                dict(kind='mutation', item='KEY', outcome='survived', at=NOW + 3,
                     source='sample'),
                dict(kind='ctest', item='linux-gcc c', outcome='failed', at=NOW + 3,
                     source='check.py'),  # not the sample's
                dict(kind='ctest', item='linux-gcc a_test', outcome='failed', at=NOW - 9,
                     source='sample')]  # an earlier sample's
        with store.Write(db):
            store.add_results(db, rows)
        h = self.history({})
        out = io.StringIO()
        status = history.verdicts(h, picks, NOW, 10, 300, False, self.db_path, out)
        text = out.getvalue()
        self.assertEqual(status, 1)
        self.assertIn('  [ok] a_test: passed (1.0 s)\n', text)
        self.assertIn('sample: FAILED: b_test (crashed), s.json#1 (survived)\n', text)
        self.assertIn('  [not run] c\n', text)
        self.assertIn('sample: 3 of 4 picks ran in 10 s of 300 s', text)
        out = io.StringIO()
        self.assertEqual(history.verdicts(h, picks[:1], NOW, 1, 300, False, 'l', out), 0)

    def test_a_run_past_its_deadline_is_stopped(self):
        log = os.path.join(self.tmp.name, 'log')
        began = time.monotonic()
        status, stopped = history.run_until(['sleep', '30'], time.monotonic() + 1, None, log)
        self.assertTrue(stopped)
        self.assertLess(time.monotonic() - began, 20)
        self.assertNotEqual(status, 0)
        # One that ignores SIGTERM is killed after the grace.
        script = 'import signal, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); ' \
                 'print("ready", flush=True); time.sleep(60)'
        with patch.object(history, 'STOP_GRACE', 1):
            status, stopped = history.run_until([sys.executable, '-c', script],
                                                time.monotonic() + 2, None, log)
        self.assertTrue(stopped)
        self.assertEqual(status, -9)
        self.assertIn('ready', Path(log).read_text())
        # The control: one that ends in time is not stopped.
        self.assertEqual(history.run_until(['true'], time.monotonic() + 30, None, log),
                         (0, False))

    def test_lengths(self):
        self.assertEqual([history.parse_length(t) for t in ('5m', '300s', '1h', '2', '1.5m')],
                         [300, 300, 3600, 120, 90])
        for bad in ('', 'five', '5d', '-5m'):
            with self.assertRaises(ValueError):
                history.parse_length(bad)

    def test_the_dependents_an_outer_run_left(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        write(tmp.name, 'build/ci-state/runs.json', json.dumps(
            {'last': {'outer': {'unreached': ['libraries/net/http', 'examples/x']}}}))
        self.assertEqual(history.unreached_dirs(tmp.name), ['libraries/net/http',
                                                            'examples/x'])
        self.assertEqual(history.unreached_dirs(os.path.join(tmp.name, 'none')), [])

    def test_rotation_counts_samples_and_what_none_reaches(self):
        items = [item('a'), item('b'), item('c'), item('d')]
        work = {'a': ({'sa': 800.0}, [1.0]), 'b': ({'sb': 800.0}, [1.0]),
                'c': ({'sc': 800.0}, [1.0]), 'd': ({'x': 1e6}, [1.0])}
        h = self.history(work)
        r = history.rotation(h, items, h.work(items), 300, per_day=12)
        # 15 + 1.5 * (100 + 1) fits the 290 s a 300 s sample leaves once, not twice: a, b
        # and c take three, d none; the last, run third, waited two samples of 2 h.
        self.assertEqual((r.samples, r.unreachable), (3, ['d']))
        self.assertEqual(sorted(k for run in r.runs for k in run), ['a', 'b', 'c'])
        self.assertEqual(r.longest, (2 * DAY / 12, r.runs[2][0]))


class StatsTest(TempStore):
    def setUp(self):
        super().setUp()
        self.ftmp = tempfile.TemporaryDirectory()
        self.f = Fixture(self.ftmp.name)

    def tearDown(self):
        self.ftmp.cleanup()
        super().tearDown()

    def test_stats_hold_recorded_runs_against_the_current_code(self):
        os.environ['VTR_HISTORY_SOURCE'] = ''
        r = record.Recorder(self.f.root, 'check.py')
        r.state = self.f.state()
        r.add([r.row(kind='ctest', item='linux-gcc a_test', preset='linux-gcc',
                     name='a_test', outcome='failed', seconds=2.0, at=NOW - 2 * DAY),
               r.row(kind='ctest', item='linux-gcc b_test', preset='linux-gcc',
                     name='b_test', outcome='passed', seconds=4.0, at=NOW - DAY)])
        write(self.f.root, 'lib/a/include/a.hpp', 'fixed\n')  # after the run: a fix
        db = store.connect(self.db_path)
        h = history.History(self.f.root, db, state=self.f.state(), specs=[], now=NOW)
        h.work = lambda items: {it.key: ({}, [1.0]) for it in items}
        out = io.StringIO()
        a = types.SimpleNamespace(test='_test$', mutations=False, length='5m', per_day=12,
                                  samples=history.ROTATION_CAP)
        self.assertEqual(history.stats(h, a, out), 0)
        text = out.getvalue()
        lines = {l.split()[0]: l for l in text.splitlines() if l.endswith(('since', 's'))
                 and not l.startswith(' ')}
        self.assertIn('NOT at its code', lines['a_test'])
        self.assertIn('failed, changed since', lines['a_test'])
        self.assertIn('at its code', lines['b_test'])
        self.assertNotIn('NOT', lines['b_test'])
        self.assertIn('   1 runs   0 passed   1 failed  last failed', lines['a_test'])
        self.assertIn('history: tests of linux-gcc: 3; 2 have run, 1 never; 2 not at their '
                      'current code (0 of them never known)\n', text)
        self.assertIn('oldest unrun at its code: a_test (last ran 2 d ago)', text)
        self.assertIn('samples of 5m that reach every one: 1 (0.1 days at 12 a day); the '
                      'longest wait 2.0 days (a_test)\n', text)


class ImportTest(TempStore):
    def test_what_the_checkout_kept_is_read_once(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        f = Fixture(tmp.name)
        write(f.root, 'build/ci-state/linux-gcc.junit.xml',
              '<testsuite><testcase name="a_test" time="0.5" status="run"/></testsuite>')
        write(f.root, 'build/ci-logs/build-test_linux-clang.log',
              '  1/1 Test  #1: b_test .....***Failed    1.50 sec\n')
        e = {'file': 'tools/x.py', 'from': 'Z = 3', 'to': 'Z = 4', 'cmd': 'true'}
        write(f.root, 'build/mutate/verdicts/20261226-120000.000001.jsonl',
              json.dumps({'run': [], 'preset': 'linux-gcc', 'timeout': None, 'entries': 1,
                          'carried': []}) + '\n' +
              json.dumps({'spec': 's.json', 'index': 0, 'entry': e, 'verdict': 'killed',
                          'why': '', 'seconds': 2.5, 'output': ''}) + '\n{"end": 0}\n')
        write(f.root, 'build/mutate/proven.json', json.dumps(
            {'version': 2, 'entries': {'K1': {'digest': 'D', 'verdict': 'killed'},
                                       'K2': {'digest': 'D', 'verdict': 'differs'}},
             'paths': [], 'reads': {}}))
        db = store.connect(self.db_path)
        out = io.StringIO()
        self.assertEqual(importer.main(f.root, db, out=out), 0)
        self.assertIn('ctest-log 1, junit 1, proven 1, verdicts 1', out.getvalue())
        got = {(r['name'] or r['item'], r['outcome'], r['source']) for r in store.results(db)}
        self.assertEqual(got, {('a_test', 'passed', 'import:junit'),
                               ('b_test', 'failed', 'import:ctest-log'),
                               ('tools/x.py: Z = 3', 'killed', 'import:verdicts'),
                               ('K1', 'killed', 'import:proven')})
        v = [r for r in store.results(db) if r['source'] == 'import:verdicts'][0]
        self.assertEqual(v['item'], history.entry_key(f.root, e, 'linux-gcc'))
        self.assertEqual(v['seconds'], 2.5)
        out = io.StringIO()
        importer.main(f.root, db, out=out)
        self.assertIn('nothing new', out.getvalue())
        self.assertEqual(len(store.results(db)), 4)


if __name__ == '__main__':
    unittest.main()
