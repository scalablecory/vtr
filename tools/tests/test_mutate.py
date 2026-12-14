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
        p = self.run_tool('--spec', self.spec)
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


if __name__ == '__main__':
    unittest.main()
