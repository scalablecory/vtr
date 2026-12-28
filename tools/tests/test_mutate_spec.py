"""tools/mutate/spec.py: the spec check (no build), `--since`, selection, `--append-to`'s
writing and the check of tests and filters, on specs and files written to a temporary
directory."""
import contextlib
import importlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import unittest.mock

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
                           'lib/c/a/x_mutations.json': '["return parse_header(x);"]\n',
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

    def checked(self, entries):
        Path(self.root, 's.json').write_text(json.dumps(entries))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(spec.check_specs(['s.json'], self.root), 1)
        return out.getvalue().splitlines()

    def test_a_stale_entry_is_told_whole_below_its_last_problem(self):
        gone = 'a line of "code" that is longer than the sixty characters which a problem quotes\n'
        lines = self.checked([entry(), entry(**{'from': gone, 'to': gone, 'filter': 'x\u00e9'}),
                              entry(**{'from': 'short'})])
        first = [i for i, l in enumerate(lines) if l.startswith('[STALE] s.json#1')]
        self.assertEqual(len(first), 2, lines)
        self.assertEqual(lines[first[1] + 1:first[1] + 5], [
            '    "from": ' + json.dumps(gone), '    "to": ' + json.dumps(gone),
            '    "cmd": "true"', '    "filter": "x\u00e9"'])
        self.assertTrue(lines[first[1] + 5].startswith('[STALE] s.json#2'), lines)
        self.assertEqual(lines.count('    "cmd": "true"'), 2, lines)  # each once
        self.assertNotIn('    "from": "alpha"', lines)  # no problem: not told

    def test_a_check_that_names_hundreds_tells_the_first_ones_whole(self):
        lines = self.checked([entry(**{'from': 'gone %d' % i}) for i in range(23)])
        self.assertEqual(sum(l.startswith('[STALE]') for l in lines), 23)
        self.assertIn('    "from": "gone 19"', lines)
        self.assertNotIn('    "from": "gone 20"', lines)
        self.assertEqual(sum('3 entries with a problem are told by their first line alone' in l
                             for l in lines), 1)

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

    def test_the_preset_recorded_is_the_one_the_test_ran_on(self):
        test = {'file': 'a.txt', 'test': 't'}
        for m, preset, want in ((test, 'kvm-x86_64', 'kvm-x86_64'), (test, 'linux-gcc', None),
                                (dict(test, preset='linux-clang'), 'kvm-x86_64', 'linux-clang'),
                                (entry(), 'kvm-x86_64', None)):  # a command names its own
            Path(self.spec).write_text('[]\n')
            self.assertEqual(spec.record(self.spec, [m, m], '/tree', preset), 1)
            [got] = json.loads(Path(self.spec).read_text())
            self.assertEqual(got.get('preset'), want)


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

    def test_check_spec_fails_for_a_preset_whose_tests_cannot_be_read(self):
        Path(self.root, 'CMakePresets.json').write_text('{"configurePresets": []}')
        path = Path(self.root, 's.json')

        def check(**kw):
            path.write_text(json.dumps([{k: v for k, v in entry(**kw).items() if v}]))
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                status = spec.check_specs(['s.json'], self.root, spec.ctest_tables(self.root))
            return status, out.getvalue()
        status, out = check(cmd=None, test='t')
        self.assertEqual(status, 1, out)
        self.assertRegex(out, r'(?m)^mutate: the tests of linux-gcc cannot be read \(.+\)$')
        self.assertEqual(out.count('[UNREAD] the tests of linux-gcc (above)'), 1)
        self.assertIn('1 entries, 1 problem(s)', out)
        # What names no test of the preset needs no reading of it.
        self.assertEqual(check()[0], 0)

    def test_several_presets_are_read_side_by_side_with_the_same_answers(self):
        Path(self.root, 'CMakePresets.json').write_text(json.dumps({'configurePresets': [
            {'name': p, 'cacheVariables': {'HAS': p}} for p in ('linux-gcc', 'other')]}))
        Path(self.root, 'CMakeLists.txt').write_text('add_test(NAME ${HAS}_t COMMAND t)\n')
        entries = [entry(test='other_t'), entry(test='other_t', preset='other'),
                   entry(test='gone', preset='gone')]
        for e in entries:
            del e['cmd']
        Path(self.root, 's.json').write_text(json.dumps(entries + [entry(preset='not_read')]))
        out, tables = io.StringIO(), spec.ctest_tables(self.root)
        # What a process of its own reads is no call here.
        with contextlib.redirect_stdout(out), unittest.mock.patch.object(
                spec.cmake_tests, 'interpret', wraps=spec.cmake_tests.interpret) as here:
            self.assertEqual(spec.check_specs(['s.json'], self.root, tables), 1)
        self.assertEqual(here.call_count, 0)
        self.assertEqual(set(tables.cache), {'linux-gcc', 'other', 'gone'})
        self.assertIn('s.json#0', out.getvalue())
        self.assertNotIn('s.json#1', out.getvalue())
        self.assertEqual(out.getvalue().count('the tests of gone cannot be read'), 1)
        self.assertIn('[UNREAD] the tests of gone', out.getvalue())

    def test_a_condition_on_a_variable_the_reader_does_not_know_is_named(self):
        Path(self.root, 'CMakePresets.json').write_text(json.dumps({'configurePresets': [
            {'name': p, 'cacheVariables': {'CMAKE_CXX_COMPILER': c}}
            for p, c in (('linux-gcc', '/usr/bin/g++-14'), ('linux-clang', 'clang++-20'))]}))
        Path(self.root, 'CMakeLists.txt').write_text(
            'if(WIN32 OR OURS)\n  add_test(NAME w COMMAND w)\nendif()\n'
            'if("${CMAKE_CXX_COMPILER_ID}" STREQUAL "Clang")\n  add_test(NAME c COMMAND c)\n'
            'endif()\nif(@)\n  add_test(NAME v COMMAND v)\nendif()\nadd_test(NAME t COMMAND t)\n')
        text = Path(self.root, 'CMakeLists.txt').read_text()

        def problems(test, condition, preset='linux-gcc'):
            Path(self.root, 'CMakeLists.txt').write_text(text.replace('@', condition))
            e = {k: v for k, v in entry(test=test, preset=preset).items() if k != 'cmd'}
            return spec.spec_problems('s.json', [e], self.root, spec.ctest_tables(self.root))
        self.assertEqual(problems('c', 'OURS', 'linux-clang'), [])  # it knows the compiler's
        for condition, name in (('CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15',
                                 'CMAKE_CXX_COMPILER_VERSION'),
                                ('"${CMAKE_SIZEOF_VOID_P}" EQUAL 4', 'CMAKE_SIZEOF_VOID_P'),
                                ('DEFINED MSVC', 'MSVC')):
            with self.subTest(condition):
                p, = problems('gone', condition)
                self.assertIn('does not know %s, and took it for empty in if(%s): ' % (
                    name, condition), p)
                self.assertEqual(problems('t', condition), [])  # found: no word of it
        # What is empty in a configure too, and a variable of the tree's own, are no guess.
        self.assertNotIn('does not know', problems('gone', 'OURS')[0])
        # Nor is one whose branches add no test, whichever is taken.
        whole = text
        for body, said in (('target_link_options(t PRIVATE x)', False),
                           ('message(STATUS "old")', False),
                           ('foreach(i 1 2)\nadd_definitions(-D${i})\nendforeach()', False),
                           ('if(OURS)\nelse()\nadd_definitions(-D)\nendif()', False),
                           ('foreach(i 1 2)\nadd_test(NAME v${i} COMMAND v)\nendforeach()', True),
                           ('if(OURS)\nelse()\nset(x 1)\nendif()', True),
                           ('if(OURS)\nset(x 1)\nendif()', True),
                           ('own()', True),
                           ('macro(more)\nendmacro()', True),
                           ('else()\nset(x 1)', True)):
            with self.subTest(body):
                text = 'macro(own)\nendmacro()\n' + whole.replace(
                    'add_test(NAME v COMMAND v)', body)
                self.assertEqual('does not know MSVC' in problems('gone', 'MSVC')[0], said)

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


PATCH = '''--- a/t.cpp
+++ b/t.cpp
@@ -1 +1,2 @@
 TEST_CASE("a frame is " "elided") {}
+TEST_CASE("a review adds this case") {}
-TEST_CASE("a removed case") {}
'''


class ReviewPatch(unittest.TestCase):
    """A review spec's filter that names a case only the review's patch adds."""

    def setUp(self):
        TestRegistration.setUp(self)
        self.addCleanup(self.dir.cleanup)
        Path(self.root, 'reviews').mkdir()
        Path(self.root, 'reviews', 'x.patch').write_text(PATCH)

    def check(self, spec_name='reviews/x-mutations.json', with_patch=None, **kw):
        e = entry(**kw)
        e.pop('cmd')
        return spec.spec_problems(spec_name, [e], self.root, self.tables.get,
                                  with_patch=with_patch)

    def test_patch_cases_are_the_added_lines_cases(self):
        self.assertEqual(spec.patch_cases(PATCH), ['a review adds this case'])

    def test_without_the_marker_the_filter_is_stale_and_the_hint_names_it(self):
        p = self.check(test='t', filter='review adds')
        self.assertEqual(len(p), 1, p)
        self.assertIn('"needs_patch": true, or --with-patch', p[0])

    def test_needs_patch_true_reads_the_patch_beside_the_spec(self):
        self.assertEqual(self.check(test='t', filter='review adds', needs_patch=True), [])
        p = self.check(test='t', filter='a removed case', needs_patch=True)
        self.assertEqual(len(p), 1, p)
        self.assertIn('(nor of its review patch)', p[0])

    def test_needs_patch_names_a_patch_by_path(self):
        self.assertEqual(self.check('s.json', test='t', filter='review adds',
                                    needs_patch='reviews/x.patch'), [])
        p = self.check('s.json', test='t', filter='review adds', needs_patch='reviews')
        self.assertTrue(any('its review patch reviews cannot be read' in x for x in p), p)
        p = self.check('s.json', 'nope.patch', test='t', filter='elided')
        self.assertTrue(any('its review patch nope.patch cannot be read' in x for x in p), p)

    def test_a_patch_not_written_yet_checks_the_entry_against_the_working_tree(self):
        Path(self.root, 'reviews', 'x.patch').unlink()
        # The review's new case is in the tree while it writes the repro.
        self.assertEqual(self.check(test='t', filter='elided', needs_patch=True), [])
        self.assertEqual(self.check('s.json', test='t', filter='elided',
                                    needs_patch='nope.patch'), [])
        p = self.check(test='t', filter='review adds', needs_patch=True)
        self.assertEqual(len(p), 1, p)
        self.assertIn('its review patch reviews/x.patch does not exist yet, so the case must '
                      'be in the working tree', p[0])

    def test_needs_patch_true_outside_a_review_spec_is_a_problem(self):
        p = self.check('s.json', test='t', filter='elided', needs_patch=True)
        self.assertEqual(len(p), 1, p)
        self.assertIn('not a review\'s X-mutations.json', p[0])
        p = self.check(test='t', filter='elided', needs_patch=3)
        self.assertIn('"needs_patch" is 3: true or a path', p[0])

    def test_with_patch_applies_to_every_entry(self):
        self.assertEqual(self.check('s.json', 'reviews/x.patch', test='t',
                                    filter='review adds'), [])


class OnlyWords(unittest.TestCase):
    def test_indices_ranges_and_new(self):
        self.assertEqual(spec.parse_only('0,2', 5), {0, 2})
        self.assertEqual(spec.parse_only('1-3, 4', 5), {1, 2, 3, 4})
        self.assertEqual(spec.parse_only('0,new', 5, {3, 4}), {0, 3, 4})
        self.assertEqual(spec.parse_only('new', 5, set()), set())
        self.assertEqual(spec.parse_only('branch,new', 5, {4}, {1, 4}), {1, 4})
        self.assertEqual(spec.parse_only('0,branch', 5, None, {2}), {0, 2})

    def test_words_it_refuses(self):
        for text, why in (('5', 'entries 0 to 4'), ('2-5', 'entries 0 to 4'),
                          ('3-1', 'low to high'), ('x', "'x' is not N, A-B, new or branch"),
                          ('1-', "'1-' is not"), ('new', 'new: no entries to compare with'),
                          ('branch', 'branch: no entries to compare with')):
            with self.assertRaises(ValueError) as e:
                spec.parse_only(text, 5)
            self.assertIn(why, str(e.exception))

    def test_ranges_prints_what_only_takes(self):
        self.assertEqual(spec.ranges([7, 0, 1, 2, 3, 9, 10]), '0-3,7,9-10')
        self.assertEqual(spec.ranges([4]), '4')
        self.assertEqual(spec.ranges([]), 'none')
        self.assertEqual(spec.parse_only(spec.ranges([7, 0, 1, 2, 3, 9, 10]), 11),
                         {0, 1, 2, 3, 7, 9, 10})


if __name__ == '__main__':
    unittest.main()
