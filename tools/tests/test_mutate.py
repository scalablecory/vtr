"""tools/mutate.py: the spec check (no build), `--since`, an expected survivor's verdict
and `--append-to`, on specs and files written to a temporary directory. The command-line
runs use `--cmd` oracles (grep, true) and a private save directory (VTR_MUTATE_SAVE), so
they never touch a real run's originals."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / 'mutate.py'
ROOT = TOOL.parents[1]
_spec = importlib.util.spec_from_file_location('vtr_mutate_tool', TOOL)
mutate = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(mutate)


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
        return mutate.spec_problems('s.json', entries, self.root)

    def test_a_valid_entry_has_no_problem(self):
        self.assertEqual(self.problems([entry(), entry(expect='survives')]), [])

    def test_text_that_is_gone_is_stale(self):
        p = self.problems([entry(**{'from': 'gamma'})])
        self.assertEqual(len(p), 1)
        self.assertIn('s.json#0', p[0])
        self.assertIn('occurs 0 times', p[0])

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
                self.assertEqual(mutate.check_specs(['ok.json'], self.root), 0)
                self.assertEqual(mutate.check_specs(['ok.json', 'bad.json'], self.root), 1)
                self.assertEqual(mutate.check_specs(['broken.json'], self.root), 1)
            finally:
                sys.stdout = old

    def test_tracked_specs_leave_plan_out(self):
        specs = mutate.tracked_specs()
        self.assertIn('tools/tests/frames_mutations.json', specs)
        self.assertFalse([s for s in specs if s.startswith('plan/')])
        self.assertTrue(all(s.endswith('mutations.json') for s in specs))


class Since(unittest.TestCase):
    def test_only_entries_missing_from_the_old_spec(self):
        old = json.dumps([entry(), entry(why='kept')])
        changed = entry(to='changed')
        self.assertEqual(mutate.new_entries([entry(), changed, entry(why='kept')], old),
                         [changed])

    def test_every_entry_when_the_spec_did_not_exist(self):
        self.assertEqual(mutate.new_entries([entry()], None), [entry()])

    def test_against_a_commit(self):
        # The spec as HEAD has it (the working copy may hold new entries).
        spec = str(ROOT / 'tools' / 'tests' / 'frames_mutations.json')
        entries = json.loads(subprocess.run(
            ['git', 'show', 'HEAD:tools/tests/frames_mutations.json'], cwd=ROOT,
            capture_output=True, text=True, check=True).stdout)
        self.assertEqual(mutate.entries_since(spec, entries, 'HEAD'), [])
        extra = entry()
        self.assertEqual(mutate.entries_since(spec, entries + [extra], 'HEAD'), [extra])
        self.assertEqual(mutate.entries_since(spec + '.none', entries, 'HEAD'), entries)


class Verdicts(unittest.TestCase):
    def verdict(self, raw, m):
        with open(os.devnull, 'w') as null:
            old, sys.stdout = sys.stdout, null
            try:
                return mutate.report(raw, '', 'label', m)
            finally:
                sys.stdout = old

    def test_an_expected_survivor_passes(self):
        got = self.verdict('survived', entry(expect='survives'))
        self.assertEqual(got, 'expected')
        self.assertEqual(self.summary([got, 'killed']), 0)

    def test_an_expected_survivor_that_is_killed_fails(self):
        got = self.verdict('killed', entry(expect='survives'))
        self.assertEqual(got, 'unexpected')
        self.assertEqual(self.summary([got]), 1)

    def test_an_unmarked_survivor_fails(self):
        got = self.verdict('survived', entry())
        self.assertEqual(got, 'survived')
        self.assertEqual(self.summary([got]), 1)

    def test_an_invalid_expected_survivor_fails(self):
        got = self.verdict('invalid', entry(expect='survives'))
        self.assertEqual(self.summary([got]), 1)

    def summary(self, results):
        with open(os.devnull, 'w') as null:
            old, sys.stdout = sys.stdout, null
            try:
                return mutate.summarize(results)
            finally:
                sys.stdout = old


class Append(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.spec = os.path.join(self.dir.name, 'm.json')

    def tearDown(self):
        self.dir.cleanup()

    def test_creates_then_appends_keeping_the_text(self):
        self.assertTrue(mutate.append_entry(self.spec, entry()))
        self.assertEqual(json.loads(Path(self.spec).read_text()), [entry()])
        Path(self.spec).write_text('[\n  {"file": "x", "why": "hand formatted"}\n]\n')
        self.assertTrue(mutate.append_entry(self.spec, entry()))
        text = Path(self.spec).read_text()
        self.assertTrue(text.startswith('[\n  {"file": "x", "why": "hand formatted"},\n'))
        self.assertEqual(json.loads(text), [{'file': 'x', 'why': 'hand formatted'}, entry()])

    def test_an_empty_list_takes_its_first_entry(self):
        Path(self.spec).write_text('[]\n')
        self.assertTrue(mutate.append_entry(self.spec, entry()))
        self.assertEqual(json.loads(Path(self.spec).read_text()), [entry()])

    def test_an_entry_already_there_is_not_repeated(self):
        mutate.append_entry(self.spec, entry())
        self.assertFalse(mutate.append_entry(self.spec, entry()))
        self.assertEqual(len(json.loads(Path(self.spec).read_text())), 1)


class CommandLine(unittest.TestCase):
    """The tool run as a command, with grep as the oracle on a file of the test's own."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.file = os.path.join(self.dir.name, 'target.txt')
        Path(self.file).write_text('keep alpha here\n')
        self.spec = os.path.join(self.dir.name, 'spec.json')
        self.env = dict(os.environ, VTR_MUTATE_SAVE=os.path.join(self.dir.name, 'save'))
        # A mutation run of these tests sets it for them: the tool must set it itself.
        self.env.pop('PYTHONDONTWRITEBYTECODE', None)

    def tearDown(self):
        self.dir.cleanup()

    def run_tool(self, *args):
        return subprocess.run([sys.executable, str(TOOL)] + list(args), cwd=ROOT,
                              env=self.env, capture_output=True, text=True, timeout=60)

    def test_append_to_records_a_killed_mutation(self):
        p = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd',
                          'grep -q alpha %s' % self.file, '--append-to', self.spec,
                          '--why', 'alpha is there')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('[killed]', p.stdout)
        got = json.loads(Path(self.spec).read_text())
        self.assertEqual(len(got), 1)
        self.assertEqual(got[0]['why'], 'alpha is there')
        self.assertEqual(got[0]['from'], 'alpha')
        self.assertEqual(os.path.realpath(os.path.join(str(ROOT), got[0]['file'])),
                         os.path.realpath(self.file))
        self.assertEqual(Path(self.file).read_text(), 'keep alpha here\n')

    def test_append_to_leaves_out_a_survivor(self):
        p = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd', 'true',
                          '--append-to', self.spec, '--why', 'w')
        self.assertEqual(p.returncode, 1)
        self.assertIn('not appended', p.stdout)
        self.assertFalse(os.path.exists(self.spec))

    def test_append_to_needs_a_why(self):
        p = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd', 'true',
                          '--append-to', self.spec)
        self.assertEqual(p.returncode, 2)

    def test_a_spec_with_an_expected_survivor_passes(self):
        Path(self.spec).write_text(json.dumps([
            {'file': self.file, 'from': 'alpha', 'to': 'omega', 'cmd': 'true',
             'expect': 'survives', 'why': 'nothing reads it'},
            {'file': self.file, 'from': 'alpha', 'to': 'omega',
             'cmd': 'grep -q alpha %s' % self.file, 'why': 'grep reads it'}]))
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('[survives]', p.stdout)
        self.assertIn('1 of 2 killed, 1 expected survivor(s)', p.stdout)

    def test_an_entry_timeout_bounds_its_command(self):
        Path(self.spec).write_text(json.dumps([
            {'file': self.file, 'from': 'alpha', 'to': 'omega', 'cmd': 'sleep 3',
             'timeout': 1}]))
        p = self.run_tool('--spec', self.spec, '--no-baseline')
        # Not assertIn: its message would quote the timeout line, which a mutation run of
        # these tests reads as its own oracle timing out (INVALID, not killed).
        self.assertTrue('baseline' not in p.stdout, 'the baseline ran')
        self.assertIn('[INVALID]', p.stdout)
        self.assertIn('timed out', p.stdout)

    def test_check_flags_a_stale_spec_without_running_it(self):
        Path(self.spec).write_text(json.dumps([
            {'file': self.file, 'from': 'gone', 'to': 'x', 'cmd': 'false'}]))
        p = self.run_tool('--spec', self.spec, '--check')
        self.assertEqual(p.returncode, 1)
        self.assertIn('[STALE]', p.stdout)
        p = self.run_tool('--check-spec', self.spec)
        self.assertEqual(p.returncode, 1)
        self.assertIn('[STALE]', p.stdout)

    def test_since_runs_only_new_entries(self):
        Path(self.spec).write_text(json.dumps([
            {'file': self.file, 'from': 'alpha', 'to': 'omega', 'cmd': 'true'}]))
        # The spec is outside the repository, so HEAD has no copy: every entry is new.
        p = self.run_tool('--spec', self.spec, '--since', 'HEAD')
        self.assertIn('1 entry added since HEAD', p.stdout)
        p = self.run_tool('--spec', self.spec, '--since', 'no-such-rev-xyz')
        self.assertEqual(p.returncode, 2)

    def test_since_leaves_out_entries_already_committed(self):
        spec = 'tools/tests/wait_mutations.json'
        entries = json.loads((ROOT / spec).read_text())
        if mutate.entries_since(str(ROOT / spec), entries, 'HEAD'):
            self.skipTest('%s differs from HEAD in this checkout' % spec)
        p = self.run_tool('--spec', spec, '--since', 'HEAD')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('0 entries added since HEAD', p.stdout)
        self.assertIn('0 of 0 killed', p.stdout)

    def spec_of(self, *entries):
        Path(self.spec).write_text(json.dumps(list(entries)))

    def test_only_runs_the_entries_at_those_indices(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='zero'),
                     entry(file=self.file, cmd='true', why='one'),
                     entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='two'))
        p = self.run_tool('--spec', self.spec, '--only', '0,2')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('2 of 3 entries selected', p.stdout)
        self.assertIn('#0 ', p.stdout)
        self.assertIn('#2 ', p.stdout)
        self.assertNotIn('#1 ', p.stdout)
        self.assertEqual(self.run_tool('--spec', self.spec, '--only', '3').returncode, 2)
        self.assertEqual(self.run_tool('--spec', self.spec, '--only', 'x').returncode, 2)

    def test_match_runs_the_entries_it_finds(self):
        self.spec_of(entry(file=self.file, cmd='true', why='a survivor'),
                     entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='a kill'))
        p = self.run_tool('--spec', self.spec, '--match', 'k[i]ll')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('1 of 2 entries selected', p.stdout)
        self.assertIn('1 of 1 killed', p.stdout)
        self.assertEqual(self.run_tool('--spec', self.spec, '--match', '(').returncode, 2)
        self.assertEqual(self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd',
                                       'true', '--match', 'x').returncode, 2)

    def test_a_failing_baseline_refuses_the_run(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s && false' % self.file),
                     entry(file=self.file, cmd='grep -q alpha %s && false' % self.file,
                           why='same oracle'))
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 1)
        self.assertIn('[BASELINE FAILS]', p.stdout)
        self.assertIn('1 oracle(s), 1 fail', p.stdout)
        self.assertNotIn('[killed]', p.stdout)
        p = self.run_tool('--spec', self.spec, '--no-baseline')
        self.assertIn('2 of 2 killed', p.stdout)
        self.assertEqual(Path(self.file).read_text(), 'keep alpha here\n')

    def test_a_passing_baseline_lets_the_run_go(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file))
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('1 oracle(s), 0 fail', p.stdout)

    def test_bytecode_is_neither_written_nor_left(self):
        mod = Path(self.dir.name, 'probe_mod.py')
        mod.write_text('X = 0\n')
        import py_compile
        # A bytecode file Python uses without looking at the source: the mutant is seen
        # only if the tool deletes it.
        cached = Path(py_compile.compile(
            str(mod), doraise=True,
            invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH))
        oracle = ('cd %s && test -n "$PYTHONDONTWRITEBYTECODE" && '
                  'python3 -c "import probe_mod, sys; sys.exit(probe_mod.X)"' % self.dir.name)
        self.assertTrue(cached.exists())
        p = self.run_tool(str(mod), '--from', 'X = 0', '--to', 'X = 1', '--cmd', oracle)
        self.assertIn('[killed]', p.stdout)
        self.assertIn('1 oracle(s), 0 fail', p.stdout)  # the variable was set
        self.assertFalse(list(Path(self.dir.name, '__pycache__').glob('probe_mod.*')))
        self.assertEqual(mod.read_text(), 'X = 0\n')

    def test_compile_with_check_reports_a_mutant_that_does_not_build(self):
        mod = Path(self.dir.name, 'm.py')
        mod.write_text('x = (1)\n')
        self.spec_of(entry(file=str(mod), **{'from': '(1)', 'to': '(1'}, cmd='false'),
                     entry(file=str(mod), **{'from': '(1)', 'to': '(2)'}, cmd='false'))
        p = self.run_tool('--spec', self.spec, '--check', '--compile')
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertEqual(p.stdout.count('[INVALID]'), 1)
        self.assertIn('2 mutant(s), 1 built, 1 did not', p.stdout)
        self.assertNotIn('baseline', p.stdout)  # no oracle ran

    def test_compile_drops_the_broken_mutant_before_the_run(self):
        mod = Path(self.dir.name, 'm.py')
        mod.write_text('x = (1)\n')
        self.spec_of(entry(file=str(mod), **{'from': '(1)', 'to': '(1'},
                           cmd='grep -q "(1)" %s' % mod),
                     entry(file=str(mod), **{'from': '(1)', 'to': '(2)'},
                           cmd='grep -q "(1)" %s' % mod))
        p = self.run_tool('--spec', self.spec, '--compile')
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn('1 of 2 killed', p.stdout)
        self.assertIn('1 invalid', p.stdout)

    def test_union_merges_a_conflict_and_other_specs(self):
        a, b, c = entry(why='a'), entry(why='b'), entry(why='c')
        common = '[\n ' + json.dumps(a)
        Path(self.spec).write_text(
            common + ',\n<<<<<<< HEAD\n ' + json.dumps(b) + '\n||||||| base\n=======\n '
            + json.dumps(c) + '\n>>>>>>> other\n]\n')
        other = os.path.join(self.dir.name, 'other.json')
        Path(other).write_text(json.dumps([a, entry(why='d')]))
        p = self.run_tool('--union', self.spec, other)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('2 entries added', p.stdout)
        self.assertEqual(json.loads(Path(self.spec).read_text()),
                         [a, b, c, entry(why='d')])
        self.assertTrue(Path(self.spec).read_text().startswith(common + ',\n ' + json.dumps(b)))


class Selection(unittest.TestCase):
    def test_only_match_and_since_combine(self):
        es = [entry(why='one'), entry(why='two'), entry(why='three', test='t', cmd=None)]
        self.assertEqual(mutate.select(es), list(enumerate(es)))
        self.assertEqual(mutate.select(es, only={0, 2}), [(0, es[0]), (2, es[2])])
        rx = mutate.re.compile('^(tw|thr|t$)')
        self.assertEqual(mutate.select(es, match=rx), [(1, es[1]), (2, es[2])])
        self.assertEqual(mutate.select(es, only={0, 1}, match=rx, keep=[es[1]]),
                         [(1, es[1])])
        self.assertEqual(mutate.select(es, match=mutate.re.compile('^omega$')),
                         [])  # "to" is not searched; "from" is
        self.assertEqual(mutate.select(es, match=mutate.re.compile('^alpha$')),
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
        return mutate.spec_problems('s.json', [e], self.root, self.tables.get)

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
        p = mutate.spec_problems('s.json', [entry(test='gone')], self.root, self.tables.get)
        self.assertEqual(p, [])


class Compile(unittest.TestCase):
    """The compile pre-pass's pieces, with a compile database of the test's own."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.d = self.dir.name
        Path(self.d, 'h.hpp').write_text('inline int h() { return 1; }\n')
        Path(self.d, 'a.cpp').write_text('#include "h.hpp"\nint f() { return h(); }\n')
        Path(self.d, 'other.cpp').write_text('int g() { return 2; }\n')
        Path(self.d, 'compile_commands.json').write_text(json.dumps([
            {'directory': self.d, 'file': os.path.join(self.d, f), 'output': f + '.o',
             'command': '/usr/bin/g++-14 -Werror -MD -MT %s.o -MF %s.d -o %s.o -c %s'
                        % (f, f, f, os.path.join(self.d, f))}
            for f in ('other.cpp', 'a.cpp')]))
        self.db = mutate.CompileDb(self.d)

    def tearDown(self):
        self.dir.cleanup()

    def test_syntax_command_writes_nothing(self):
        cmd = mutate.syntax_command(self.db.units[0])
        self.assertEqual(cmd[:2], ['/usr/bin/g++-14', '-Werror'])
        self.assertEqual(cmd[cmd.index('-o') + 1], os.devnull)
        for flag in ('-MD', '-MT', '-MF', 'other.cpp.o', 'other.cpp.d'):
            self.assertNotIn(flag, cmd)

    def test_a_header_finds_a_unit_that_includes_it(self):
        self.assertEqual(self.db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'a.cpp'))
        self.assertIsNone(self.db.unit_for(os.path.join(self.d, 'nobody.hpp')))

    def test_ninja_deps_name_the_including_units(self):
        text = ('other.cpp.o: #deps 2, deps mtime 1 (VALID)\n    other.cpp\n    h.hpp\n\n'
                'a.cpp.o: #deps 1, deps mtime 1 (VALID)\n    a.cpp\n\n')
        self.assertEqual(mutate.parse_ninja_deps(text),
                         {'other.cpp.o': ['other.cpp', 'h.hpp'], 'a.cpp.o': ['a.cpp']})
        Path(self.d, '.ninja_deps').write_text('')
        self.db._deps = {os.path.join(self.d, 'other.cpp.o'): {os.path.join(self.d, 'h.hpp')}}
        self.assertEqual(self.db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'other.cpp'))

    def test_a_unit_of_the_test_is_preferred(self):
        Path(self.d, 'other.cpp').write_text('#include "h.hpp"\n')
        units = json.loads(Path(self.d, 'compile_commands.json').read_text())
        units[1]['output'] = 'CMakeFiles/t.dir/a.cpp.o'
        Path(self.d, 'compile_commands.json').write_text(json.dumps(units))
        db = mutate.CompileDb(self.d)
        self.assertEqual(db.unit_for(os.path.join(self.d, 'h.hpp'))['file'],
                         os.path.join(self.d, 'other.cpp'))
        self.assertEqual(db.unit_for(os.path.join(self.d, 'h.hpp'), 't')['file'],
                         os.path.join(self.d, 'a.cpp'))

    @unittest.skipUnless(os.path.exists('/usr/bin/g++-14'), 'needs g++-14')
    def test_a_header_mutant_is_compiled_through_its_unit(self):
        h = os.path.join(self.d, 'h.hpp')
        self.assertEqual(mutate.compile_check(h, self.db)[0], 'built')
        Path(h).write_text('inline int h() { return 1 }\n')
        verdict, why = mutate.compile_check(h, self.db)
        self.assertEqual(verdict, 'invalid')
        self.assertIn('a.cpp', why)
        self.assertFalse(list(Path(self.d).glob('*.o')))

    def test_unplaceable_files_are_unchecked(self):
        Path(self.d, 'x.txt').write_text('')
        self.assertEqual(mutate.compile_check(os.path.join(self.d, 'x.txt'), self.db)[0],
                         'unchecked')
        Path(self.d, 'lone.cpp').write_text('')
        self.assertEqual(mutate.compile_check(os.path.join(self.d, 'lone.cpp'), self.db)[0],
                         'unchecked')


class At(unittest.TestCase):
    """--at REV, with the tool copied into a repository of the test's own."""

    def test_a_mutation_runs_against_the_older_tree(self):
        with tempfile.TemporaryDirectory() as d:
            def git(*args):
                return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t',
                                       *args], cwd=d, capture_output=True, text=True,
                                      check=True).stdout.strip()
            git('init', '-q')
            Path(d, 'tools').mkdir()
            for f in ('mutate.py', 'cmake_tests.py'):
                Path(d, 'tools', f).write_text((ROOT / 'tools' / f).read_text())
            Path(d, 'f.txt').write_text('alpha\n')
            git('add', '-A')
            git('commit', '-q', '-m', 'old')
            old = git('rev-parse', 'HEAD')
            Path(d, 'f.txt').write_text('beta\n')
            git('commit', '-q', '-am', 'new')
            tool = os.path.join(d, 'tools', 'mutate.py')
            env = dict(os.environ, VTR_MUTATE_SAVE=os.path.join(d, 'save'))
            args = [sys.executable, tool, 'f.txt', '--from', 'alpha', '--to', 'omega',
                    '--cmd', 'grep -q alpha f.txt']
            p = subprocess.run(args, cwd=d, env=env, capture_output=True, text=True)
            self.assertIn('occurs 0 times', p.stdout)  # not in the current tree
            p = subprocess.run(args + ['--at', old], cwd=d, env=env, capture_output=True,
                               text=True)
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
            self.assertIn('[killed]', p.stdout)
            at = Path(d, 'build', 'mutate-at', old[:12])
            self.assertEqual((at / 'f.txt').read_text(), 'alpha\n')
            self.assertEqual(Path(d, 'f.txt').read_text(), 'beta\n')
            p = subprocess.run(args + ['--at', 'no-such-rev'], cwd=d, env=env,
                               capture_output=True, text=True)
            self.assertEqual(p.returncode, 2)


if __name__ == '__main__':
    unittest.main()
