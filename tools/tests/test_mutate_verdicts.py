"""tools/mutate/: the verdicts of a run as a command gives them: an oracle that skips on this
machine or that a signal ended. The runs use shell oracles on a file of the test's own, in a
repository of the test's own (mutate_tree.py) and with a private save directory
(VTR_MUTATE_SAVE). Mutations: tools/tests/mutate_mutations.json."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mutate_tree  # noqa: E402

ROOT = TOOL = None  # the repository of these tests and its mutate.py
# What a script test prints when it skips, as check.py passes it on. Built here: a mutation
# run of these tests would take the whole word in a failure's text for its own oracle's.
SKIPS = 'echo "SKIP: no exfatprogs here"; echo "a: SKIP""PED"; exit 1'


def setUpModule():
    global ROOT, TOOL
    d = tempfile.TemporaryDirectory()
    unittest.addModuleCleanup(d.cleanup)
    ROOT = Path(d.name).resolve()
    TOOL = mutate_tree.make(ROOT)


class Runs(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.file = self.dir / 'target.txt'
        self.file.write_text('keep alpha here\n')
        self.spec = self.dir / 'spec.json'
        self.save = self.dir / 'save'
        self.env = dict(os.environ, VTR_MUTATE_SAVE=str(self.save))
        self.env.pop('PYTHONDONTWRITEBYTECODE', None)
        self.kill = 'grep -q alpha %s' % self.file

    def run_tool(self, *args):
        p = subprocess.run([sys.executable, str(TOOL), *map(str, args)], cwd=ROOT,
                           env=self.env, capture_output=True, text=True, timeout=60)
        self.assertEqual(p.stderr, '')
        self.assertEqual(self.file.read_text(), 'keep alpha here\n')
        return p.stdout, p.returncode

    def entry(self, cmd, why='w', **kw):
        return dict({'file': str(self.file), 'from': 'alpha', 'to': 'omega', 'cmd': cmd,
                     'why': why}, **kw)

    def spec_of(self, *entries):
        self.spec.write_text(json.dumps(entries))


class SkipsHere(Runs):
    def test_its_entries_are_left_out_and_named_and_the_run_is_no_full_pass(self):
        self.spec_of(self.entry(SKIPS, 'a'), self.entry(SKIPS, 'b'), self.entry(self.kill),
                     self.entry(SKIPS, 'c'))
        out, status = self.run_tool('--spec', self.spec)
        self.assertEqual(status, 4, out)
        self.assertEqual(out.count('[SKIPS HERE] '), 1, out)  # a line for each oracle
        self.assertIn('on the unmodified tree: no exfatprogs here\n', out)
        self.assertIn('mutate: spec.json: 3 entries (0-1,3): not run, the oracle skips on this '
                      'machine (above)\n', out)
        self.assertTrue(out.endswith(
            'mutate: 1 of 1 killed; 3 NOT RUN, their oracle skips here\n'), out)

    def test_a_survivor_beside_them_still_fails_the_run(self):
        self.spec_of(self.entry(SKIPS), self.entry('true'))
        self.assertEqual(self.run_tool('--spec', self.spec)[1], 1)

    def test_a_run_of_nothing_else_is_no_pass(self):
        out, status = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd', SKIPS)
        self.assertEqual(status, 4, out)
        self.assertIn('mutate: the mutation: not run, the oracle skips', out)

    def test_a_mutant_that_makes_its_test_skip_is_judged(self):
        self.spec_of(self.entry('%s || { %s; }' % (self.kill, SKIPS)))
        out, status = self.run_tool('--spec', self.spec)
        self.assertEqual(status, 1, out)
        self.assertIn('[INVALID] #0 ', out)


class Signals(Runs):
    def test_an_oracle_that_someone_ended_kills_no_mutant(self):
        self.spec_of(self.entry('%s || kill -9 $$' % self.kill))
        out, status = self.run_tool('--spec', self.spec)
        self.assertEqual(status, 1, out)
        self.assertIn('[INVALID] #0 ', out)
        self.assertIn('SIGKILL ended the test', out)


if __name__ == '__main__':
    unittest.main()
