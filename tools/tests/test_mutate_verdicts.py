"""tools/mutate/: the verdicts of a run as a command gives them: an oracle that skips on this
machine or that a signal ended, the verdict files, --show-output and --rerun-failed. The
runs use shell oracles on a file of the test's own, in a repository of the test's own
(mutate_tree.py) and with a private save directory (VTR_MUTATE_SAVE). Mutations:
tools/tests/mutate_mutations.json."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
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


class Files(Runs):
    def files(self):
        return sorted(self.save.glob('verdicts/*.jsonl'))

    def lines(self, file=None):
        return [json.loads(l) for l in (file or self.files()[-1]).read_text().splitlines()]

    def test_a_run_writes_each_verdict_with_what_a_failure_printed(self):
        self.spec_of(self.entry(self.kill, 'a'), self.entry('echo heard; true', 'b'),
                     self.entry(self.kill, 'c', **{'from': 'gone'}))
        out, status = self.run_tool('--spec', self.spec, '--keep-going', '-q')
        self.assertEqual(status, 1, out)
        head, *judged, end = self.lines()
        self.assertIn('each verdict goes to %s\n' % os.path.relpath(self.files()[0], ROOT), out)
        self.assertEqual((head['run'][0], head['preset'], head['timeout'], head['entries'],
                          head['carried'], end), ('--spec', 'linux-gcc', None, 3, [],
                                                  {'end': 1}))
        self.assertEqual([(o['index'], o['verdict'], o['output']) for o in judged],
                         [(2, 'invalid', ''), (0, 'killed', ''), (1, 'survived', 'heard\n')])
        self.assertEqual(judged[0]['why'], 'the text to replace occurs 0 times (must be once)')
        self.assertEqual({o['spec'] for o in judged}, {os.path.relpath(self.spec, ROOT)})
        self.assertEqual(judged[1]['entry']['why'], 'a')

    def test_a_killed_run_keeps_the_verdicts_it_had(self):
        self.spec_of(self.entry(self.kill), self.entry('%s || sleep 60' % self.kill, 'slow'))
        p = subprocess.Popen([sys.executable, str(TOOL), '--spec', str(self.spec), '-q'],
                             cwd=ROOT, env=self.env, stdout=subprocess.DEVNULL)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        end = time.monotonic() + 10
        while not self.files() or len(self.lines()) < 2:
            self.assertLess(time.monotonic(), end, 'no verdict was written')
            time.sleep(0.02)
        p.kill()
        p.wait()
        self.file.write_text('keep alpha here\n')
        self.assertEqual([o.get('verdict') for o in self.lines()], [None, 'killed'])
        out, status = self.run_tool('--rerun-failed')
        self.assertEqual(status, 0, out)
        self.assertIn(': 1 of its 2 entries have a verdict; 0 to rerun, on linux-gcc\n', out)

    def test_the_last_files_are_kept(self):
        self.spec_of(self.entry(self.kill))
        written = []
        for _ in range(12):
            out, status = self.run_tool('--spec', self.spec)
            self.assertEqual(status, 0, out)
            written.append(self.files()[-1])
        kept = self.files()
        self.assertEqual(kept, written[-10:])
        # One that shows, checks or runs nothing leaves them alone.
        for more in (['--list'], ['--estimate'], ['--check'], ['--check', '--compile']):
            self.run_tool('--spec', self.spec, *more)
        self.spec_of()
        self.run_tool('--spec', self.spec)
        self.assertEqual(self.files(), kept)

    def test_show_output_prints_the_end_of_what_did_not_pass(self):
        self.spec_of(self.entry('seq 100 199; true'), self.entry('echo no; ' + self.kill),
                     self.entry('true'))
        out, _ = self.run_tool('--spec', self.spec, '--show-output')
        shown = [l[6:] for l in out.splitlines() if l.startswith('    | ')]
        self.assertEqual(shown, [str(n) for n in range(160, 200)] +
                         ['(the oracle printed nothing)'])
        out, _ = self.run_tool('--spec', self.spec)
        self.assertNotIn('    | ', out)

    def test_rerun_failed_runs_the_entries_that_did_not_pass(self):
        fixed = self.dir / 'fixed'
        self.spec_of(self.entry(self.kill, 'a'),
                     self.entry('test ! -e %s || %s' % (fixed, self.kill), 'b'),
                     self.entry(self.kill, 'c', **{'from': 'gone'}),
                     self.entry('true', 'd', expect='survives'),
                     self.entry(self.kill, 'e', expect='survives'))
        self.assertEqual(self.run_tool('--spec', self.spec, '--keep-going')[1], 1)
        first = self.files()[-1]
        # What stopped the whole run fails as before, and so does what that kept from running.
        for _ in range(2):
            out, status = self.run_tool('--rerun-failed')
            self.assertEqual(status, 1, out)
            self.assertIn('; 3 to rerun, on linux-gcc\n', out)
            self.assertIn('no oracle ran', out)
        fixed.touch()
        self.spec_of(self.entry(self.kill, 'c'),  # repaired, and elsewhere in the spec
                     self.entry(self.kill, 'a'),
                     self.entry('test ! -e %s || %s' % (fixed, self.kill), 'b'),
                     self.entry(self.kill, 'e'))
        out, status = self.run_tool('--rerun-failed')
        self.assertEqual(status, 0, out)
        self.assertEqual([l.split()[1] for l in out.splitlines() if l.startswith('[killed]')],
                         ['#0', '#2', '#3'])
        out, status = self.run_tool('--rerun-failed')
        self.assertEqual(status, 0, out)
        self.assertIn('3 of its 3 entries have a verdict; 0 to rerun', out)
        self.spec_of(self.entry(self.kill, 'a'))
        out, status = self.run_tool('--rerun-failed', first)  # that run's, not the last one's
        self.assertIn('; 3 to rerun', out)
        self.assertEqual(out.count('[GONE] '), 3, out)

    def test_rerun_failed_runs_as_that_run_did(self):
        second = self.dir / 'second.json'
        second.write_text(json.dumps([self.entry('true', 'x')]))
        self.spec_of(self.entry('true', 'y'), self.entry(self.kill, 'z'))
        self.run_tool('--spec', '%s,%s' % (self.spec, second), '-p', 'linux-clang',
                      '--timeout', '7')
        for more, preset, timeout in (((), 'linux-clang', 7),
                                      (('-p', 'linux-gcc', '--timeout', '9'), 'linux-gcc', 9)):
            out, status = self.run_tool('--rerun-failed', *more)
            self.assertEqual(status, 1, out)
            self.assertIn('[SURVIVED] spec.json#0 ', out)
            self.assertIn('[SURVIVED] second.json#0 ', out)
            head = self.lines()[0]
            self.assertEqual((head['preset'], head['timeout'], head['entries']),
                             (preset, timeout, 2))

    def test_rerun_failed_reruns_a_single_mutation(self):
        self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd', 'true')
        out, status = self.run_tool('--rerun-failed')
        self.assertEqual(status, 1, out)
        self.assertIn('[SURVIVED] ', out)

    def test_rerun_failed_refuses_what_it_cannot_use(self):
        def refused(*args):
            p = subprocess.run([sys.executable, str(TOOL), *map(str, args)], cwd=ROOT,
                               env=self.env, capture_output=True, text=True, timeout=60)
            self.assertEqual(p.returncode, 2, p.stdout)
            return p.stderr
        self.assertIn('no run here has written its verdicts', refused('--rerun-failed'))
        self.assertIn('is no verdict file', refused('--rerun-failed', self.file_of('{}\n')))
        self.assertIn('error: --rerun-failed: ', refused('--rerun-failed', self.file_of('x\n')))
        self.spec_of(self.entry('true'))
        for more in (('--spec', self.spec), ('--since', 'HEAD'), ('--at', 'HEAD'),
                     ('--append-to', self.spec)):
            self.assertIn('selects the entries itself', refused(*more, '--rerun-failed'))

    def file_of(self, text):
        path = self.dir / 'other.jsonl'
        path.write_text(text)
        return path


class Signals(Runs):
    def test_an_oracle_that_someone_ended_kills_no_mutant(self):
        self.spec_of(self.entry('%s || kill -9 $$' % self.kill))
        out, status = self.run_tool('--spec', self.spec)
        self.assertEqual(status, 1, out)
        self.assertIn('[INVALID] #0 ', out)
        self.assertIn('SIGKILL ended the test', out)


if __name__ == '__main__':
    unittest.main()
