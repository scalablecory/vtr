"""tools/mutate/spec.py: the spec check (no build), `--since`, selection, `--append-to`'s
writing and the check of tests and filters, on specs and files written to a temporary
directory."""
import importlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]
ROOT = TOOLS.parent


def load(name):
    """tools/mutate/NAME, imported by path under the package name vtr_mutate (a plain
    `mutate` could be another tool's module in one discover run)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


spec = load('spec')


def entry(**kw):
    m = {'file': 'a.txt', 'from': 'alpha', 'to': 'omega', 'cmd': 'true', 'why': 'w'}
    m.update(kw)
    return m


class SpecCheck(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        Path(self.root, 'a.txt').write_text('alpha beta beta\n')

    def tearDown(self):
        self.dir.cleanup()

    def problems(self, entries):
        return spec.spec_problems('s.json', entries, self.root)

    def test_a_valid_entry_has_no_problem(self):
        self.assertEqual(self.problems([entry(), entry(expect='survives')]), [])

    def test_text_that_is_gone_is_stale(self):
        p = self.problems([entry(**{'from': 'gamma'})])
        self.assertEqual(len(p), 1)
        self.assertIn('s.json#0', p[0])
        self.assertIn('occurs 0 times', p[0])

    def test_text_that_moved_to_another_file_of_the_component_names_it(self):
        for path, text in {'lib/c/CMakeLists.txt': '\n',
                           'lib/c/src/old.cpp': 'int old_value;\n',
                           'lib/c/include/c/new.hpp': 'return parse_header(x);\n',
                           'lib/c/build/gen.cpp': 'return parse_header(x);\n',
                           'lib/d/src/d.cpp': 'return parse_header(x);\n'}.items():
            Path(self.root, path).parent.mkdir(parents=True, exist_ok=True)
            Path(self.root, path).write_text(text)
        p = self.problems([entry(file='lib/c/src/old.cpp', **{'from': 'parse_header(x)'})])
        self.assertEqual(len(p), 1)
        self.assertIn("occurs 0 times (must be once): 'parse_header(x)'; it is in "
                      'lib/c/include/c/new.hpp (moved', p[0])
        # Short text is found anywhere by chance: not looked for.
        p = self.problems([entry(file='lib/c/src/old.cpp', **{'from': 'return'})])
        self.assertNotIn('it is in', p[0])
        # A file with no CMakeLists.txt above it: its own directory is searched.
        Path(self.root, 'tools/pkg').mkdir(parents=True)
        Path(self.root, 'tools/pkg/a.py').write_text('x = 1\n')
        Path(self.root, 'tools/pkg/b.py').write_text('def helper_name():\n')
        Path(self.root, 'tools/c.py').write_text('def helper_name():\n')
        self.assertEqual(spec.moved_to('tools/pkg/a.py', 'def helper_name', self.root),
                         ['tools/pkg/b.py'])
        self.assertEqual(spec.moved_to('lib/c/src/old.cpp', 'int old_value;', self.root), [])

    def test_text_that_occurs_twice_is_stale(self):
        p = self.problems([entry(), entry(**{'from': 'beta'})])
        self.assertEqual(len(p), 1)
        self.assertIn('s.json#1', p[0])
        self.assertIn('occurs 2 times', p[0])

    def test_a_missing_file_is_stale(self):
        p = self.problems([entry(file='gone.txt')])
        self.assertEqual(len(p), 1)
        self.assertIn('cannot read the file', p[0])

    def test_an_entry_without_an_oracle_is_stale(self):
        e = entry()
        del e['cmd']
        p = self.problems([e])
        self.assertEqual(len(p), 1)
        self.assertIn('neither "test" nor "cmd"', p[0])

    def test_an_entry_missing_its_text_is_stale(self):
        e = entry()
        del e['to']
        self.assertIn('no "to"', self.problems([e])[0])

    def test_an_unknown_expectation_is_stale(self):
        p = self.problems([entry(expect='killed')])
        self.assertEqual(len(p), 1)
        self.assertIn('"expect"', p[0])

    def test_a_why_that_says_it_survives_needs_the_expectation(self):
        whys = ('the hook runs once (survives: no test faults)', 'x. SURVIVES on a host',
                'Survives, defensive: no input reaches it', 'expected survivor (equivalent)',
                'a guard; surviving: nothing reaches it')
        for why in whys:
            p = self.problems([entry(why=why)])
            self.assertEqual(len(p), 1, why)
            self.assertIn('says it survives, but it has no "expect"', p[0])
            self.assertEqual(self.problems([entry(why=why, expect='survives')]), [], why)
        # A why about how survivors are handled, not one that records a survivor.
        for why in ('an expected survivor fails the run', '--append-to records a mutation '
                    'that survived', 'the survivors are listed', 'it survives the restart'):
            self.assertEqual(self.problems([entry(why=why)]), [], why)

    def test_a_mutation_that_changes_nothing_is_stale(self):
        p = self.problems([entry(to='alpha')])
        self.assertEqual(len(p), 1)
        self.assertIn('the same', p[0])

    def test_check_specs_fails_on_a_problem_and_counts_entries(self):
        Path(self.root, 'ok.json').write_text(json.dumps([entry()]))
        Path(self.root, 'bad.json').write_text(json.dumps([entry(), entry(**{'from': 'x'})]))
        Path(self.root, 'broken.json').write_text('[')
        with open(os.devnull, 'w') as null:
            old, sys.stdout = sys.stdout, null
            try:
                self.assertEqual(spec.check_specs(['ok.json'], self.root), 0)
                self.assertEqual(spec.check_specs(['ok.json', 'bad.json'], self.root), 1)
                self.assertEqual(spec.check_specs(['broken.json'], self.root), 1)
            finally:
                sys.stdout = old

    def test_tracked_specs_leave_plan_out(self):
        specs = spec.tracked_specs(str(ROOT))
        self.assertIn('tools/tests/frames_mutations.json', specs)
        self.assertFalse([s for s in specs if s.startswith('plan/')])
        self.assertTrue(all(s.endswith('mutations.json') for s in specs))


class Since(unittest.TestCase):
    def test_only_entries_missing_from_the_old_spec(self):
        old = json.dumps([entry(), entry(why='kept')])
        changed = entry(to='changed')
        self.assertEqual(spec.new_entries([entry(), changed, entry(why='kept')], old),
                         [changed])

    def test_every_entry_when_the_spec_did_not_exist(self):
        self.assertEqual(spec.new_entries([entry()], None), [entry()])

    def test_against_a_commit(self):
        # The spec as HEAD has it (the working copy may hold new entries).
        path = str(ROOT / 'tools' / 'tests' / 'frames_mutations.json')
        entries = json.loads(subprocess.run(
            ['git', 'show', 'HEAD:tools/tests/frames_mutations.json'], cwd=ROOT,
            capture_output=True, text=True, check=True).stdout)
        self.assertEqual(spec.entries_since(path, entries, 'HEAD', str(ROOT)), [])
        extra = entry()
        self.assertEqual(spec.entries_since(path, entries + [extra], 'HEAD', str(ROOT)),
                         [extra])
        self.assertEqual(spec.entries_since(path + '.none', entries, 'HEAD', str(ROOT)),
                         entries)


class Append(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.spec = os.path.join(self.dir.name, 'm.json')

    def tearDown(self):
        self.dir.cleanup()

    def test_creates_then_appends_keeping_the_text(self):
        self.assertTrue(spec.append_entry(self.spec, entry()))
        self.assertEqual(json.loads(Path(self.spec).read_text()), [entry()])
        Path(self.spec).write_text('[\n  {"file": "x", "why": "hand formatted"}\n]\n')
        self.assertTrue(spec.append_entry(self.spec, entry()))
        text = Path(self.spec).read_text()
        self.assertTrue(text.startswith('[\n  {"file": "x", "why": "hand formatted"},\n'))
        self.assertEqual(json.loads(text), [{'file': 'x', 'why': 'hand formatted'}, entry()])

    def test_an_empty_list_takes_its_first_entry(self):
        Path(self.spec).write_text('[]\n')
        self.assertTrue(spec.append_entry(self.spec, entry()))
        self.assertEqual(json.loads(Path(self.spec).read_text()), [entry()])

    def test_an_entry_already_there_is_not_repeated(self):
        spec.append_entry(self.spec, entry())
        self.assertFalse(spec.append_entry(self.spec, entry()))
        self.assertEqual(len(json.loads(Path(self.spec).read_text())), 1)


class Selection(unittest.TestCase):
    def test_only_match_and_since_combine(self):
        es = [entry(why='one'), entry(why='two'), entry(why='three', test='t', cmd=None)]
        self.assertEqual(spec.select(es), list(enumerate(es)))
        self.assertEqual(spec.select(es, only={0, 2}), [(0, es[0]), (2, es[2])])
        rx = spec.re.compile('^(tw|thr|t$)')
        self.assertEqual(spec.select(es, match=rx), [(1, es[1]), (2, es[2])])
        self.assertEqual(spec.select(es, only={0, 1}, match=rx, keep=[es[1]]),
                         [(1, es[1])])
        self.assertEqual(spec.select(es, match=spec.re.compile('^omega$')),
                         [])  # "to" is not searched; "from" is
        self.assertEqual(spec.select(es, match=spec.re.compile('^alpha$')),
                         list(enumerate(es)))


class TestRegistration(unittest.TestCase):
    """--check-spec's test and filter checks, against a table given by the test."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        Path(self.root, 'a.txt').write_text('alpha\n')
        Path(self.root, 't.cpp').write_text('TEST_CASE("a frame is " "elided") {}\n')
        src = [os.path.join(self.root, 't.cpp')]
        self.tables = {'linux-gcc': {'t': src, 'u': src, 'script': None},
                       'linux-clang': {'c': src}, 'odd': None}

    def tearDown(self):
        self.dir.cleanup()

    def problems(self, **kw):
        e = entry(**kw)
        e.pop('cmd')
        return spec.spec_problems('s.json', [e], self.root, self.tables.get)

    def test_a_registered_test_and_a_matching_filter_pass(self):
        self.assertEqual(self.problems(test='t'), [])
        self.assertEqual(self.problems(test='t,u'), [])
        self.assertEqual(self.problems(test='t', filter='frame is elided'), [])
        self.assertEqual(self.problems(test='c', preset='linux-clang', filter='elided'), [])

    def test_an_unregistered_test_is_stale(self):
        p = self.problems(test='gone')
        self.assertEqual(len(p), 1)
        self.assertIn("'gone' is not a ctest name in linux-gcc", p[0])
        self.assertIn('not a ctest name', self.problems(test='t,gone')[0])
        self.assertIn('in linux-clang', self.problems(test='t', preset='linux-clang')[0])

    def test_a_filter_matching_no_case_is_stale(self):
        p = self.problems(test='t', filter='a frame is kept')
        self.assertEqual(len(p), 1)
        self.assertIn('in no TEST_CASE name of t', p[0])

    def test_a_filter_on_a_script_or_several_tests_is_stale(self):
        self.assertIn('not a harness test binary', self.problems(test='script', filter='x')[0])
        self.assertIn('applies to one test', self.problems(test='t,u', filter='elided')[0])

    def test_an_unreadable_preset_is_not_checked(self):
        self.assertEqual(self.problems(test='gone', preset='odd'), [])

    def test_a_cmd_entry_is_not_looked_up(self):
        p = spec.spec_problems('s.json', [entry(test='gone')], self.root, self.tables.get)
        self.assertEqual(p, [])

    def test_stats_count_oracles_and_what_was_checked(self):
        Path(self.root, 'macro.cpp').write_text('VTR_CASES(x)\n')
        self.tables['linux-gcc']['m'] = [os.path.join(self.root, 'macro.cpp')]
        es = [entry(),                                     # a command
              entry(cmd=None, test='t', filter='elided'),  # checked
              entry(cmd=None, test='t', filter='kept'),    # checked, a problem
              entry(cmd=None, test='gone', filter='x'),    # test problem: filter skipped
              entry(cmd=None, test='m', filter='x'),       # no TEST_CASE: skipped
              entry(cmd=None, test='t,u', filter='x'),     # checked, a problem
              entry(cmd=None, test='script', filter='x'),  # checked, a problem
              entry(cmd=None, test='c', preset='linux-clang'),
              entry(cmd=None, test='t', preset='odd', filter='x')]  # unreadable preset
        counts = spec.collections.Counter()
        spec.spec_problems('s.json', es, self.root, self.tables.get, counts)
        self.assertEqual(dict(counts), {
            'oracle cmd': 1, 'oracle linux-gcc': 6, 'oracle linux-clang': 1, 'oracle odd': 1,
            'test checked': 7, 'test unchecked': 1, 'filter checked': 4,
            'filter skipped': 3})
        self.assertEqual(spec.stats_lines(counts).splitlines(), [
            'mutate: check-spec: entries per oracle: cmd 1, linux-clang 1, linux-gcc 6, '
            'odd 1',
            'mutate: check-spec: tests 7 checked, 1 unchecked; filters 4 checked, 3 skipped'])
        counts = spec.collections.Counter()
        spec.spec_problems('s.json', es[1:2], self.root, None, counts)  # no tables
        self.assertEqual(counts['test unchecked'], 1)
        self.assertEqual(counts['filter skipped'], 1)


if __name__ == '__main__':
    unittest.main()
