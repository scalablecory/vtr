"""tools/mutate/cli.py: the tool run as a command. The runs use `--cmd` oracles (grep, true)
on files of the test's own, in a repository of the test's own (mutate_tree.py) and with a
private save directory (VTR_MUTATE_SAVE), so they never touch a real run's originals."""
import contextlib
import functools
import gc
import importlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mutate_tree  # noqa: E402

TOOLS = Path(__file__).resolve().parents[1]
ROOT = TOOL = None  # the repository of these tests and its mutate.py


def setUpModule():
    global ROOT, TOOL
    d = tempfile.TemporaryDirectory()
    unittest.addModuleCleanup(d.cleanup)
    ROOT = Path(d.name).resolve()
    TOOL = mutate_tree.make(ROOT)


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
apply = load('apply')
cli = load('cli')
oracle = load('oracle')
DOC = 'mutate.py\n\nthe help'


def entry(**kw):
    m = {'file': 'a.txt', 'from': 'alpha', 'to': 'omega', 'cmd': 'true', 'why': 'w'}
    m.update(kw)
    return m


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

    def test_append_to_takes_a_list_of_proposed_entries_over_one_baseline(self):
        ran = os.path.join(self.dir.name, 'ran')
        cmd = 'echo x >> %s; grep -q alpha %s' % (ran, self.file)
        proposed = [
            {'file': self.file, 'from': 'alpha', 'to': 'omega', 'cmd': cmd, 'why': 'killed'},
            {'file': self.file, 'from': 'here', 'to': 'there', 'cmd': cmd, 'why': 'survived'},
            {'file': self.file, 'from': 'keep', 'to': 'kept', 'cmd': cmd, 'why': 'expected',
             'expect': 'survives'},
            {'file': self.file, 'from': 'alpha here', 'to': 'x', 'cmd': cmd, 'why': 'killed 2'}]
        batch = os.path.join(self.dir.name, 'proposed.json')
        Path(batch).write_text(json.dumps(proposed))
        Path(self.spec).write_text('[\n {"why": "there before"}\n]\n')
        p = self.run_tool('--spec', batch, '--append-to', self.spec)
        self.assertEqual(p.returncode, 1, p.stdout)  # one survived
        self.assertIn('mutate: %s: 3 appended, 1 not appended (not killed)\n' % self.spec,
                      p.stdout)
        rel = os.path.relpath(self.file, ROOT)
        self.assertEqual(json.loads(Path(self.spec).read_text()), [{'why': 'there before'}] + [
            dict(m, file=rel) for m in proposed if m['why'] != 'survived'])
        self.assertEqual(Path(ran).read_text(), 'x\n' * 5)  # one baseline, four mutants
        p = self.run_tool('--spec', batch, '--append-to', self.spec, '--only', '0')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('mutate: %s: 0 appended, 1 already there\n' % self.spec, p.stdout)

    def test_append_to_refuses_a_list_it_cannot_record(self):
        batch = os.path.join(self.dir.name, 'proposed.json')
        oracle_ran = os.path.join(self.dir.name, 'ran')
        good = {'file': self.file, 'from': 'alpha', 'to': 'omega', 'why': 'w',
                'cmd': 'touch %s' % oracle_ran}
        bare = {k: v for k, v in good.items() if k != 'why'}
        for entries, args, text in (
                ([good, bare], ['--append-to', self.spec], 'every entry needs a "why": #1 '),
                ([good], ['--append-to', self.spec, '--why', 'x'], 'its own "why", not --why'),
                ([good], ['--append-to', batch], 'is the list of proposed entries itself')):
            Path(batch).write_text(json.dumps(entries))
            p = self.run_tool('--spec', batch, *args)
            self.assertEqual(p.returncode, 2, p.stdout)
            self.assertIn(text, p.stderr)
        self.assertFalse(os.path.exists(oracle_ran))
        self.assertFalse(os.path.exists(self.spec))

    def test_append_to_records_the_preset_the_run_was_given(self):
        a = mock.Mock(append_to=self.spec, why=None, preset='kvm-x86_64',
                      proved=[{'file': 'a.txt', 'test': 't', 'why': 'w'}])
        with contextlib.redirect_stdout(io.StringIO()):
            cli.append_proved(a, self.dir.name)
        self.assertEqual(json.loads(Path(self.spec).read_text()), [
            {'file': 'a.txt', 'test': 't', 'why': 'w', 'preset': 'kvm-x86_64'}])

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

    def run_in_process(self, *args):
        """(output, exit status) of the tool's main run in this process, so a test can
        lower the scaled limit's floor."""
        out = io.StringIO()
        # Its SIGTERM handler is the command's, not this test process's.
        with mock.patch.dict(os.environ, self.env, clear=True), \
                mock.patch.object(cli.signal, 'signal'), contextlib.redirect_stdout(out):
            status = cli.main(DOC, list(args), str(ROOT))
        return out.getvalue(), status

    def test_a_preset_that_no_one_uses_does_not_pass_in_silence(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='w'))
        Path(self.dir.name, 'CMakePresets.json').write_text(json.dumps({'configurePresets': [
            {'name': 'base'}, {'name': 'any', 'hidden': True}, {'name': 'linux-clang'}]}))
        known = spec.preset_names(self.dir.name)
        self.assertEqual(known, ['linux-clang'])
        err = io.StringIO()
        with mock.patch.object(cli.specs, 'preset_names', return_value=known), \
                contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as e:
            self.run_in_process('--spec', self.spec, '--only', '0', '-p', 'nosuch')
        self.assertEqual(e.exception.code, 2)
        self.assertIn('-p nosuch: CMakePresets.json has no such preset', err.getvalue())
        note = 'mutate: -p linux-clang changes nothing here: '
        out, status = self.run_in_process('--spec', self.spec, '-p', 'linux-clang')
        self.assertEqual((status, note in out), (0, True), out)
        out, status = self.run_in_process('--spec', self.spec)
        self.assertEqual((status, 'changes nothing' in out), (0, False), out)
        self.spec_of({k: v for k, v in entry(file=self.file, test='core_test').items()
                      if k != 'cmd'})
        out, status = self.run_in_process('--spec', self.spec, '-p', 'linux-clang', '--list')
        self.assertEqual((status, 'changes nothing' in out), (0, False), out)

    def test_the_summary_of_a_quiet_run_is_its_last_line(self):
        self.assertIsNone(cli.progress(['killed', 'survived'], 2, 60))
        self.assertEqual(cli.progress(['killed', 'expected'], 3, 61),
                         'mutate: 2 of 3 entries done after 1 min')

    def test_a_quiet_run_says_how_far_it_is(self):
        self.spec_of(entry(file=self.file, cmd='true', why='a survivor'),
                     entry(file=self.file, why='slow', cmd='grep -q alpha %s || '
                           '{ sleep 1; false; }' % self.file))
        line = 'mutate: 1 of 2 entries done after 0 min, 1 not killed\n'
        with mock.patch.object(cli, 'TELL_EVERY', 0.05):
            out, _ = self.run_in_process('--spec', self.spec, '--quiet')
            self.assertIn(line, out)
            self.assertTrue(out.endswith('1 of 2 killed (1 survived, 0 invalid, 0 killed but '
                                         'expected to survive)\n'), out)  # and it ended
            out, _ = self.run_in_process('--spec', self.spec)
            self.assertNotIn('entries done', out)
        out, _ = self.run_in_process('--spec', self.spec, '--quiet')
        self.assertNotIn('entries done', out)  # not within a minute

    def test_a_script_mutant_s_limit_is_scaled_from_its_oracle_s_baseline(self):
        script = Path(self.dir.name, 'target.py')
        script.write_text('X = "alpha"\n')
        # Quick unmutated; the mutant makes it slow, as a unittest diff of a long list does.
        self.spec_of({'file': str(script), 'from': 'alpha', 'to': 'omega',
                      'cmd': 'grep -q alpha %s || exec sleep 30' % script})
        with mock.patch.object(oracle, 'FLOOR', 1):
            start = time.monotonic()
            out, status = self.run_in_process('--spec', self.spec)
            took = time.monotonic() - start
            self.assertEqual(status, 1, out)
            self.assertIn('[INVALID]', out)
            self.assertIn('its baseline', out)
            self.assertLess(took, 15, out)
            # An explicit --timeout is the limit, unscaled.
            out, status = self.run_in_process('--spec', self.spec, '--timeout', '2')
            self.assertIn('[INVALID]', out)
            self.assertNotIn('its baseline', out)
        self.assertEqual(script.read_text(), 'X = "alpha"\n')

    def test_a_run_in_process_leaves_no_file_open(self):
        script = Path(self.dir.name, 'target.py')
        script.write_text('X = "alpha"\n')
        self.spec_of({'file': str(script), 'from': 'alpha', 'to': 'omega',
                      'cmd': 'grep -q alpha %s' % script})
        with warnings.catch_warnings(record=True) as seen:
            warnings.simplefilter('always', ResourceWarning)
            # A .py mutant is compiled twice: before any oracle, and by its oracle's run.
            out, status = self.run_in_process('--spec', self.spec)
            gc.collect()
        self.assertEqual(status, 0, out)
        self.assertIn('[killed]', out)
        unclosed = [str(w.message) for w in seen if w.category is ResourceWarning]
        self.assertEqual(unclosed, [])

    def test_test_runs_the_entries_whose_oracle_is_that_test(self):
        log = Path(self.dir.name, 'log')
        # Never run: a "test" of no ctest name would make the whole spec stale.
        one = entry(file=self.file, cmd='tools/check.py test x_test', why='one')
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='zero'), one,
                     entry(file=self.file, cmd='echo run >> %s; grep -q alpha %s'
                           % (log, self.file), why='two'))
        p = self.run_tool('--spec', self.spec, '--test', str(log) + ',other', '--quiet')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('spec.json: 1 of 3 entries selected', p.stdout)
        self.assertIn('1 of 1 killed', p.stdout)
        self.assertEqual(log.read_text(), 'run\nrun\n')  # the baseline and the mutant
        p = self.run_tool('--spec', self.spec, '--test', 'x_test', '--indices')
        self.assertEqual(p.stdout.splitlines()[-1], 'spec.json: 1')
        p = self.run_tool('--spec', self.spec, '--test', 'nothing', '--list')
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn("no selected entry's oracle is nothing", p.stdout)
        self.track('one', 'test_one.py')  # else the lack of a spec would refuse it too
        p = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd', 'true',
                          '--test', 'x')
        self.assertEqual(p.returncode, 2)

    def track(self, name, test):
        """A spec of one entry, whose oracle is `test`, tracked until the test ends."""
        path = ROOT / (name + '_mutations.json')
        path.write_text(json.dumps([
            {'file': self.file, 'from': 'alpha', 'to': 'omega', 'why': 'w',
             'cmd': 'python3 -m unittest tools/tests/' + test}]))
        self.addCleanup(mutate_tree.git, ROOT, 'rm', '-q', '-f', path.name)
        mutate_tree.git(ROOT, 'add', path.name)

    def test_test_without_a_spec_selects_from_every_tracked_spec(self):
        self.track('one', 'test_one.py')
        self.track('other', 'test_other.py')
        p = self.run_tool('--test', 'tools/tests/test_one.py', '--indices')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue(re.search(r'^one_mutations\.json: 0', p.stdout, re.M), p.stdout)
        self.assertNotIn('other_mutations.json', p.stdout)  # its oracle is another test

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
        self.assertIn('spec.json: 1 of 1 entries selected since HEAD (1 entry)\n', p.stdout)
        p = self.run_tool('--spec', self.spec, '--since', 'no-such-rev-xyz')
        self.assertEqual(p.returncode, 2)

    def hold_lock(self):
        """A process that holds the save directory's lock as a live run does, and the PID
        it wrote; stopped at cleanup."""
        save = self.env['VTR_MUTATE_SAVE']
        os.makedirs(save, exist_ok=True)
        holder = subprocess.Popen([sys.executable, '-c', (
            'import fcntl, os, sys, time\n'
            'f = open(sys.argv[1], "a+")\n'
            'fcntl.flock(f, fcntl.LOCK_EX)\n'
            'f.write("%d\\n" % os.getpid()); f.flush()\n'
            'print("held", flush=True)\n'
            'time.sleep(60)\n'), os.path.join(save, 'lock')], stdout=subprocess.PIPE,
            text=True)
        self.addCleanup(holder.stdout.close)
        self.addCleanup(holder.wait)
        self.addCleanup(holder.kill)
        self.assertEqual(holder.stdout.readline().strip(), 'held')
        return holder.pid

    def leftover(self, text):
        """An original a run saved for target.txt and has not restored yet."""
        tree = apply.Tree(str(ROOT), self.env['VTR_MUTATE_SAVE'])
        path = apply.saved_path(tree, os.path.relpath(self.file, str(ROOT)))
        Path(path).write_text(text)
        return path

    def test_a_live_run_s_lock_refuses_a_second_run(self):
        pid = self.hold_lock()
        orig = self.leftover('the live run saved this\n')
        for args in ([self.file, '--from', 'alpha', '--to', 'omega', '--cmd', 'true'],
                     ['--restore']):
            p = self.run_tool(*args)
            self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
            self.assertIn('another mutate.py run (PID %d) holds' % pid, p.stdout)
            # The live run's mutant stays as it is: its original is its own to restore.
            self.assertEqual(Path(self.file).read_text(), 'keep alpha here\n')
            self.assertTrue(os.path.exists(orig), 'a live run\'s original was restored')

    def test_a_run_in_progress_refuses_a_second_one_and_names_its_pid(self):
        save = self.env['VTR_MUTATE_SAVE']
        os.makedirs(save)
        Path(save, 'lock').write_text('99999999\n')  # a dead run's, taken over
        first = subprocess.Popen(
            [sys.executable, str(TOOL), self.file, '--from', 'alpha', '--to', 'omega',
             '--cmd', 'sleep 5', '--no-baseline', '--no-compile'], cwd=ROOT, env=self.env,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(first.wait)
        self.addCleanup(first.terminate)  # SIGTERM: it restores the file as it ends
        # Wait (bounded) for its mutant: it holds the lock from before the mutant is written.
        for _ in range(200):
            if 'omega' in Path(self.file).read_text():
                break
            self.assertIsNone(first.poll(), 'the first run ended before its mutant')
            time.sleep(0.05)
        else:
            self.fail('the first run wrote no mutant')
        p = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd', 'true')
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn('another mutate.py run (PID %d) holds' % first.pid, p.stdout)
        self.assertIn('omega', Path(self.file).read_text(), "the first run's mutant was "
                      'restored under it')

    def test_a_dead_run_s_lock_is_taken_over(self):
        save = self.env['VTR_MUTATE_SAVE']
        os.makedirs(save)
        # A PID past pid_max: no process has it.
        Path(save, 'lock').write_text('99999999\n')
        self.leftover('keep alpha here\n')
        p = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd',
                          'grep -q alpha %s' % self.file)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('restored first', p.stdout)
        self.assertIn('[killed]', p.stdout)
        self.assertNotEqual(Path(save, 'lock').read_text(), '99999999\n')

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

    def test_only_takes_ranges(self):
        kill = 'grep -q alpha %s' % self.file
        self.spec_of(*[entry(file=self.file, cmd=kill, why='e%d' % i) for i in range(5)])
        p = self.run_tool('--spec', self.spec, '--only', '1-2,4')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('3 of 5 entries selected', p.stdout)
        self.assertEqual(re.findall(r'\[killed\] #(\d) ', p.stdout), ['1', '2', '4'])
        p = self.run_tool('--spec', self.spec, '--only', '3-5')
        self.assertEqual(p.returncode, 2)
        self.assertIn('the spec has entries 0 to 4', p.stderr)

    def test_indices_prints_the_selection_as_only_takes_it(self):
        self.spec_of(*[entry(file=self.file, why='kill' if i in (0, 1, 2, 5) else 'other')
                       for i in range(6)])
        second = os.path.join(self.dir.name, 'second.json')
        Path(second).write_text(json.dumps([entry(file=self.file, why='other')]))
        self.hold_lock()  # it writes nothing: a live run does not refuse it
        p = self.run_tool('--spec', '%s,%s' % (self.spec, second), '--match', 'kill',
                          '--indices')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('\nspec.json: 0-2,5\nsecond.json: none\n', '\n' + p.stdout)
        self.assertNotIn('[killed]', p.stdout)
        self.assertEqual(self.run_tool('--spec', self.spec, '--indices', '--check').returncode,
                         2)

    def test_entry_numbers_are_said_to_be_0_based(self):
        note = "#N is an entry's 0-based index in its spec (the first entry is #0)"
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='zero'),
                     entry(file=self.file, **{'from': 'gone'}))
        # --only 0 runs and also checks the whole spec (its #1 is stale): one note.
        for args in (('--only', '0'), ('--list',), ('--check',)):
            p = self.run_tool('--spec', self.spec, *args)
            self.assertEqual(p.stdout.count(note), 1, (args, p.stdout))
        p = self.run_tool('--spec', self.spec, '--estimate')
        self.assertNotIn(note, p.stdout)  # it numbers nothing
        p = self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd',
                          'grep -q alpha %s' % self.file)
        self.assertNotIn(note, p.stdout)  # a single mutation has no number

    def test_several_specs_run_with_one_summary(self):
        kill = 'grep -q alpha %s' % self.file
        self.spec_of(entry(file=self.file, cmd=kill, why='first kill'))
        second = os.path.join(self.dir.name, 'second.json')
        Path(second).write_text(json.dumps([entry(file=self.file, cmd=kill, why='second kill'),
                                            entry(file=self.file, cmd='true', why='survivor')]))
        p = self.run_tool('--spec', '%s,%s' % (self.spec, second))
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertEqual(len(re.findall(r'(?m)^mutate: \d+ of \d+ killed', p.stdout)), 1,
                         p.stdout)  # one summary line
        self.assertIn('2 of 3 killed', p.stdout)
        self.assertIn('spec.json#0 ', p.stdout)
        self.assertIn('second.json#1 ', p.stdout)
        p = self.run_tool('--spec', '%s,%s' % (self.spec, second), '--match', 'kill')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('2 of 2 killed', p.stdout)
        p = self.run_tool('--spec', '%s,%s' % (self.spec, second), '--only', '0')
        self.assertEqual(p.returncode, 2)
        Path(second).write_text(json.dumps([{'file': self.file, 'from': 'gone', 'to': 'x',
                                             'cmd': 'false'}]))
        p = self.run_tool('--spec', '%s,%s' % (self.spec, second), '--check')
        self.assertEqual(p.returncode, 1)
        self.assertIn('second.json#0', p.stdout)
        self.assertIn('2 spec(s)', p.stdout)

    def test_repeated_spec_options_all_run(self):
        kill = 'grep -q alpha %s' % self.file
        self.spec_of(entry(file=self.file, cmd=kill, why='first kill'))
        second = os.path.join(self.dir.name, 'second.json')
        Path(second).write_text(json.dumps([entry(file=self.file, cmd=kill, why='second')]))
        p = self.run_tool('--spec', self.spec, '--spec', second)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('[killed] spec.json#0 ', p.stdout)
        self.assertIn('[killed] second.json#0 ', p.stdout)
        self.assertIn('\nmutate: 2 of 2 killed\n', p.stdout)

    def test_each_spec_s_summary_prints_when_it_finishes(self):
        log = Path(self.dir.name, 'log')
        kill = 'echo run >> %s; grep -q alpha %s' % (log, self.file)
        self.spec_of(entry(file=self.file, cmd=kill, why='first kill'),
                     entry(file=self.file, cmd='true', why='a survivor'))
        second = os.path.join(self.dir.name, 'second.json')
        Path(second).write_text(json.dumps([entry(file=self.file, cmd=kill, why='second')]))
        p = self.run_tool('--spec', '%s,%s' % (self.spec, second))
        self.assertEqual(p.returncode, 1, p.stdout)
        first = p.stdout.index('\nmutate: spec.json: 1 of 2 killed (1 survived')
        self.assertLess(first, p.stdout.index('second.json#0 '))
        self.assertLess(p.stdout.index('\nmutate: second.json: 1 of 1 killed\n'),
                        p.stdout.index('\nmutate: 2 of 3 killed'))
        # The shared oracle's baseline ran once, in the first spec: two mutants and one
        # baseline ran it.
        self.assertEqual(log.read_text().count('run'), 3, p.stdout)

    def test_a_spec_whose_baseline_fails_is_refused_and_the_others_run(self):
        self.spec_of(entry(file=self.file, cmd='false', why='broken oracle'))
        second = os.path.join(self.dir.name, 'second.json')
        Path(second).write_text(json.dumps([entry(file=self.file,
                                                  cmd='grep -q alpha %s' % self.file)]))
        p = self.run_tool('--spec', '%s,%s' % (self.spec, second))
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn('mutate: refused spec.json: an oracle fails', p.stdout)
        self.assertIn('[killed] second.json#0 ', p.stdout)
        self.assertIn('the specs spec.json did not run', p.stdout)
        self.assertNotIn('NOT RUN', p.stdout)  # said once, of the whole spec
        self.assertIn('\nmutate: 1 of 1 killed\n', p.stdout)

    def test_list_and_estimate_run_nothing(self):
        log = Path(self.dir.name, 'log')
        self.spec_of(entry(file=self.file, cmd='echo run >> %s; true' % log, why='one'),
                     entry(file=self.file, cmd='echo run >> %s; true' % log, why='two'),
                     entry(file=self.file, cmd=None, test='no_such_test', why='a test',
                           preset='qemu-riscv32'))
        self.hold_lock()  # nothing is written: a live run does not refuse them
        p = self.run_tool('--spec', self.spec, '--list')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('#0 %s: one  [echo run' % os.path.relpath(self.file, ROOT), p.stdout)
        self.assertIn('#2 ', p.stdout)
        self.assertIn('mutate: spec.json: 3 entries (cmd 2, image 1), 2 oracle(s), ',
                      p.stdout)
        for flag in ('--estimate', '--dry-run'):
            p = self.run_tool('--spec', self.spec, flag, '--match', '^(one|two)$')
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
            self.assertNotIn('#0 ', p.stdout)
            # The machine's load raises the high end, from 45 s.
            self.assertRegex(p.stdout, r'mutate: spec.json: 2 entries \(cmd 2\), 1 oracle\(s\), '
                             r'2 s? ?to \d+ (s|min)( at a load of \d+)? \(0 of 2 entries '
                             r'measured, 2 guessed\)\n')
        self.assertFalse(log.exists(), p.stdout)
        self.assertEqual(Path(self.file).read_text(), 'keep alpha here\n')
        p = self.run_tool('--spec', self.spec, '--list', '--check')
        self.assertEqual(p.returncode, 2)

    def test_check_spec_options_add_up(self):
        self.spec_of(entry(file=self.file))
        bad = os.path.join(self.dir.name, 'bad.json')
        Path(bad).write_text(json.dumps([entry(file=self.file, **{'from': 'gone'})]))
        p = self.run_tool('--check-spec', self.spec, '--check-spec', bad)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn('2 spec(s)', p.stdout)
        self.assertEqual(self.run_tool('--check-spec', self.spec, '--changed').returncode, 2)
        self.assertEqual(self.run_tool('--spec', self.spec, '--changed').returncode, 2)
        p = self.run_tool('--spec', self.spec, '--with-patch', 'x.patch')
        self.assertEqual(p.returncode, 2)
        self.assertIn('--with-patch goes with --check-spec or --check', p.stderr)

    def test_match_runs_the_entries_it_finds(self):
        self.spec_of(entry(file=self.file, cmd='true', why='a survivor'),
                     entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='a kill'))
        p = self.run_tool('--spec', self.spec, '--match', 'k[i]ll')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('1 of 2 entries selected', p.stdout)
        self.assertIn('1 of 1 killed', p.stdout)
        for more in ((), ('--list',)):  # a word with a slip in it reads as all killed
            p = self.run_tool('--spec', self.spec, '--match', 'kiII', *more)
            self.assertEqual(p.returncode, 1, p.stdout)
            self.assertTrue(p.stdout.endswith('mutate: no entry matches kiII\n'), p.stdout)
        self.assertEqual(self.run_tool('--spec', self.spec, '--match', '(').returncode, 2)
        self.assertEqual(self.run_tool(self.file, '--from', 'alpha', '--to', 'omega', '--cmd',
                                       'true', '--match', 'x').returncode, 2)

    def test_a_selection_checks_the_whole_spec_first(self):
        # The stale entry is not selected; the run reports it and fails, after running the
        # entry it selected.
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='a kill'),
                     entry(**{'file': self.file, 'from': 'gone', 'why': 'stale'}))
        for selector in (('--match', 'k[i]ll'), ('--only', '0'), ('--since', 'HEAD')):
            p = self.run_tool('--spec', self.spec, *selector)
            self.assertEqual(p.returncode, 1, p.stdout)
            self.assertIn('[STALE] ', p.stdout)
            self.assertIn('the whole spec has problems', p.stdout)
            if selector[0] != '--since':
                self.assertIn('1 of 1 killed', p.stdout)

    def test_a_selection_of_a_sound_spec_passes_the_whole_check(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='a kill'),
                     entry(file=self.file, cmd='true', why='a survivor'))
        p = self.run_tool('--spec', self.spec, '--match', 'k[i]ll')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('1 spec(s), 2 entries, 0 problem(s)', p.stdout)

    def test_a_failing_baseline_refuses_the_run(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s && false' % self.file),
                     entry(file=self.file, cmd='grep -q alpha %s && false' % self.file,
                           why='same oracle'))
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 1)
        self.assertIn('[BASELINE FAILS]', p.stdout)
        self.assertIn('1 oracle(s), 1 fail', p.stdout)
        self.assertNotIn('[killed]', p.stdout)
        self.assertNotIn('of 0 killed', p.stdout)  # no summary of a run that did not run
        p = self.run_tool('--spec', self.spec, '--no-baseline')
        self.assertIn('2 of 2 killed', p.stdout)
        self.assertEqual(Path(self.file).read_text(), 'keep alpha here\n')

    def test_the_entries_of_a_failing_oracle_are_left_out_and_the_others_run(self):
        good = 'grep -q alpha %s' % self.file
        for extra, summary in (([], 'mutate: 2 of 2 killed\n'),
                               # A survivor beside them still shows as one.
                               ([entry(file=self.file, cmd='true')], 'mutate: 2 of 3 killed (1 ')):
            self.spec_of(entry(file=self.file, cmd=good), entry(file=self.file, cmd='false'),
                         entry(file=self.file, cmd='false'), entry(file=self.file, cmd=good),
                         *extra)
            p = self.run_tool('--spec', self.spec)
            self.assertEqual(p.returncode, 1, p.stdout)
            self.assertRegex(p.stdout, r'2 of %d entries NOT RUN \(1-2\): their oracle fails'
                             % (4 + len(extra)))
            self.assertIn('mutate: 2 entries did not run (their oracle fails', p.stdout)
            self.assertIn(summary, p.stdout)
            self.assertNotIn(' #1 ', p.stdout)
        p = self.run_tool('--spec', self.spec, '--only', '0,3')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertNotIn('NOT RUN', p.stdout)

    def test_a_mutant_that_cannot_be_written_never_reaches_an_oracle(self):
        log = Path(self.dir.name, 'log')
        self.spec_of(entry(file=self.file, **{'from': 'absent'},
                           cmd='echo run >> %s; false' % log))
        for extra in ([], ['--no-compile']):  # the compile pass, or the check before it
            p = self.run_tool('--spec', self.spec, *extra)
            self.assertEqual(p.returncode, 1, p.stdout)
            self.assertIn('[INVALID] #0 ', p.stdout)
            self.assertFalse(log.exists(), p.stdout)

    def test_a_passing_baseline_lets_the_run_go(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file))
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('1 oracle(s), 0 fail', p.stdout)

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
        self.spec_of(entry(file=str(mod), **{'from': '(1)', 'to': '(2)'}, cmd='false'))
        p = self.run_tool('--spec', self.spec, '--check', '--compile')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertNotIn('baseline', p.stdout)  # nor when every mutant builds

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

    def test_a_broken_mutant_fails_the_run_and_the_others_run(self):
        log = Path(self.dir.name, 'log')
        kill = 'echo run >> %s; grep -q alpha %s' % (log, self.file)
        mod = Path(self.dir.name, 'm.py')
        mod.write_text('x = (1)\n')
        self.spec_of(entry(file=self.file, cmd=kill, why='sound'))
        second = os.path.join(self.dir.name, 'second.json')
        Path(second).write_text(json.dumps([entry(file=str(mod), **{'from': '(1)', 'to': '(1'},
                                                  cmd=kill)]))
        for more in ((), ('--keep-going',)):  # the old name of what every run does
            log.unlink(missing_ok=True)
            p = self.run_tool('--spec', '%s,%s' % (self.spec, second), *more)
            self.assertEqual(p.returncode, 1, p.stdout)
            self.assertIn('[INVALID] second.json#0 ', p.stdout)
            self.assertIn('mutate: 1 of 2 selected mutant(s) cannot be written or do not build '
                          '(above): the others run, and the exit status is 1', p.stdout)
            self.assertIn('[killed] spec.json#0 ', p.stdout)
            self.assertIn('\nmutate: 1 of 2 killed (0 survived, 1 invalid', p.stdout)
            self.assertEqual(log.read_text().count('run'), 2)  # not one for the broken mutant

    def test_a_run_over_ten_minutes_needs_yes(self):
        cmd = 'grep -q alpha %s' % self.file
        self.spec_of(*[entry(file=self.file, cmd=cmd, why='entry %d' % i) for i in range(2)])
        save = Path(self.env['VTR_MUTATE_SAVE'])
        save.mkdir()

        def record(seconds):
            (save / 'times.json').write_text(json.dumps(
                {'version': 1, 'mutant': {'cmd ' + cmd: [seconds]}, 'run': {'cmd ' + cmd: [1]}}))
        record(400)  # two mutants at 320 to 520 s each, a low end over ten minutes
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 2, p.stdout)
        cost = r'11 to \d+ min( at a load of \d+)? \(measured\)'  # 18 min without a load
        self.assertRegex(p.stdout, r'mutate: spec.json: 2 entries \(cmd 2\), 1 oracle\(s\), '
                         + cost + '\n')
        self.assertRegex(p.stdout, 'mutate: refused: ' + cost + ': over 10 min needs --yes\n')
        self.assertIn('\nmutate: all at once: tools/mutate.py --spec %s --yes\n'
                      % shlex.quote(self.spec), p.stdout)
        self.assertNotIn('[killed]', p.stdout)
        # The middle counts, not only the low end: 2 of 256 to 416 s.
        record(320)
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 2, p.stdout)
        self.assertRegex(p.stdout, r'refused: 9 to \d+ min')
        p = self.run_tool('--spec', self.spec, '--yes')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('2 of 2 killed', p.stdout)
        # Two entries of which only the high end passes the limit run; the run is recorded.
        record(240)
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertRegex(p.stdout, r' 6 to \d+ min( at a load of \d+)? \(measured\)')
        got = json.loads((save / 'times.json').read_text())
        self.assertEqual(len(got['mutant']['cmd ' + cmd]), 3)
        self.assertEqual(len(got['run']['cmd ' + cmd]), 2)
        # What the run took beyond its oracles: something, and less than all of it.
        (own,), = got['tool'].values()
        self.assertEqual(list(got['tool']), ['cmd'])
        self.assertTrue(0 < own < 60, own)

    def slow(self, name, *seconds):
        """A spec NAME.json with an entry for each oracle that `seconds` says was timed."""
        path = Path(self.dir.name, name + '.json')
        cmds = ['grep -q alpha %s # %s%d' % (self.file, name, i) for i in range(len(seconds))]
        path.write_text(json.dumps([entry(file=self.file, cmd=c, why=c[-2:]) for c in cmds]))
        times = Path(self.env['VTR_MUTATE_SAVE'], 'times.json')
        times.parent.mkdir(exist_ok=True)
        old = json.loads(times.read_text()) if times.exists() else {
            'version': 1, 'mutant': {}, 'run': {}}
        for c, s in zip(cmds, seconds):
            old['mutant']['cmd ' + c], old['run']['cmd ' + c] = [s], [1]
        times.write_text(json.dumps(old))
        return str(path)

    def offered(self, *args):
        """The commands of a refused run's lines, {what they are for: words}."""
        p = self.run_tool(*args)
        self.assertEqual(p.returncode, 2, p.stdout)
        found = [l.removeprefix('mutate: ').split(': tools/mutate.py ')
                 for l in p.stdout.splitlines() if ': tools/mutate.py ' in l]
        return {k: shlex.split(v) for k, v in found}

    def test_as_many_mutants_compile_at_once_as_was_said(self):
        class Asked(Exception):
            pass
        for given, jobs, check in ((3, 3, False), (0, 1, True)):
            a = mock.Mock(no_compile=False, jobs=given, check=check)
            with mock.patch.object(cli.compile_, 'compile_pass', side_effect=Asked) as asked, \
                    mock.patch.object(cli.apply, 'applicable', return_value=([], 0)), \
                    self.assertRaises(Asked):
                cli.run_groups(a, [('s', [])], mock.Mock(), 1, 1, [], None, 0, 0, None, None,
                               None)
            self.assertEqual(asked.call_args.args[-1], jobs)
            # Before a run the pass has a limit; --check --compile is the pass alone.
            until = asked.call_args.kwargs['until']
            self.assertEqual(until == float('inf'), check)
            self.assertLessEqual(check or until - time.monotonic(), cli.compile_.LIMIT)

    def test_a_refused_run_names_a_part_that_fits(self):
        spec = self.slow('a', *[130] * 6)  # 14 min; each fits alone at any load of a test run
        given = ['--spec', spec, '-q', '-j', '2', '--timeout', '9']
        got = self.offered(*given)
        part = got.pop('a part that fits')
        self.assertEqual(got, {
            'then what is left, again in parts': [*given, '--skip-proven'],
            'all at once': [*given, '--yes']})
        self.assertEqual([part[0], part[2], *part[4:]],
                         ['--spec', '--only', '-j', '2', '--timeout', '9', '--quiet'])
        self.assertRegex(part[3], r'^0(-[1-3])?$')
        p = self.run_tool(*part)
        self.assertEqual(p.returncode, 0, p.stdout)
        count = int(part[3][-1]) + 1
        self.assertIn('mutate: %d of %d killed' % (count, count), p.stdout)

    def test_the_part_of_a_since_run_carries_the_reason_and_how_near(self):
        m = entry()
        a = mock.Mock(at=None, rerun_failed=None, places={id(m): ('s.json', 0)}, since='HEAD',
                      reason='entry,case', only=None, match=None, by_test=None, near_hunks=0,
                      preset=cli.specs.DEFAULT_PRESET, jobs=cli.compile_.JOBS, timeout=None,
                      append_to=None, ignore_added=False, all_inputs=False, skip_proven=False,
                      no_compile=False, no_baseline=False, show_output=False, quiet=False)
        self.assertEqual(cli.part_words(a, [('s', [(0, m)])], []),
                         ['--spec', 's.json', '--since', 'HEAD', '--reason', 'entry,case',
                          '--near-hunks', '0'])

    def test_whole_specs_that_fit_are_named_with_the_selection(self):
        a, b = self.slow('a', 5, 5), self.slow('b', 900)
        got = self.offered('--spec', '%s,%s' % (a, b), '--match', 'alpha|[ab]0')
        part = got['a part that fits']
        self.assertEqual([os.path.basename(part[1]), *part[2:]],
                         ['a.json', '--match', 'alpha|[ab]0'])
        p = self.run_tool(*part)
        self.assertIn('mutate: 2 of 2 killed', p.stdout)

    def test_a_part_of_a_rerun_names_the_entries_that_failed(self):
        a, b = self.slow('a', 5, 5), self.slow('b', 5)
        times = Path(self.env['VTR_MUTATE_SAVE'], 'times.json')
        known = json.loads(times.read_text())
        for path in (a, b):  # they survive, and are thought to take long the next time
            found = json.loads(Path(path).read_text())
            for m in found[-1:]:
                known['mutant']['cmd true ' + m['why']] = [400 if path == a else 900]
                known['run']['cmd true ' + m['why']] = [1]
                m['cmd'] = 'true ' + m['why']
            Path(path).write_text(json.dumps(found))
        times.write_text(json.dumps(known))
        self.run_tool('--spec', '%s,%s' % (a, b), '--yes')
        known['mutant']['cmd true a1'] = [40]
        times.write_text(json.dumps(known))
        part = self.offered('--rerun-failed')['a part that fits']
        self.assertEqual([os.path.basename(part[1]), *part[2:]], ['a.json', '--only', '1'])

    def test_a_run_of_which_no_entry_fits_is_offered_whole_only(self):
        self.assertEqual(list(self.offered('--spec', self.slow('a', 5000))), ['all at once'])

    def test_a_run_with_an_oracle_that_gave_no_verdict_does_not_time_the_tool(self):
        kill = 'grep -q alpha %s' % self.file
        times = Path(self.env['VTR_MUTATE_SAVE'], 'times.json')
        for cmd, verdict in ((kill + ' || { echo no ctest test named x; false; }', '[INVALID]'),
                             ('! ' + kill, '[BASELINE FAILS]')):
            self.spec_of(entry(file=self.file, cmd=kill), entry(file=self.file, cmd=cmd))
            self.assertIn(verdict, self.run_tool('--spec', self.spec).stdout)
            if times.exists():
                self.assertEqual(json.loads(times.read_text())['tool'], {}, verdict)
        self.spec_of(entry(file=self.file, cmd=kill))
        self.run_tool('--spec', self.spec)
        self.assertEqual(list(json.loads(times.read_text())['tool']), ['cmd'])

    def test_a_refusal_on_guesses_says_so(self):
        self.spec_of(*[entry(file=self.file, cmd='true %d' % (i % 2), why='entry %d' % i)
                       for i in range(2100)])
        p = self.run_tool('--spec', self.spec)
        self.assertEqual(p.returncode, 2, p.stdout[-600:])
        self.assertIn('(0 of 2100 entries measured, 2100 guessed): over 10 min needs --yes; '
                      'what is not measured can be several times too high\n', p.stdout)

    def test_a_run_compiles_its_mutants_before_any_oracle(self):
        mod = Path(self.dir.name, 'm.py')
        mod.write_text('x = (1)\n')
        # The oracle prints a mark per run: the broken mutant must not reach it.
        log = Path(self.dir.name, 'log')
        oracle = 'echo run >> %s; grep -q "(1)" %s' % (log, mod)
        self.spec_of(entry(file=str(mod), **{'from': '(1)', 'to': '(1'}, cmd=oracle),
                     entry(file=str(mod), **{'from': '(1)', 'to': '(2)'}, cmd=oracle))
        p = self.run_tool('--spec', self.spec, '--since', 'HEAD')
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn('2 mutant(s), 1 built, 1 did not', p.stdout)
        self.assertLess(p.stdout.index('mutate: compile:'), p.stdout.index('[killed]'))
        self.assertEqual(log.read_text().count('run'), 2)  # the baseline and one mutant
        log.unlink()
        p = self.run_tool('--spec', self.spec, '--no-compile', '--since', 'HEAD')
        self.assertNotIn('mutate: compile:', p.stdout)
        self.assertIn('[INVALID]', p.stdout)  # the oracle's own compile of a .py mutant
        p = self.run_tool('--spec', self.spec, '--compile', '--no-compile')
        self.assertEqual(p.returncode, 2)
        self.assertIn('contradict', p.stderr)

    def test_quiet_prints_what_was_not_killed_and_the_summary(self):
        self.spec_of(entry(file=self.file, cmd='grep -q alpha %s' % self.file, why='a kill'),
                     entry(file=self.file, cmd='true', why='a survivor'))
        p = self.run_tool('--spec', self.spec, '--quiet')
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertNotIn('[killed]', p.stdout)
        self.assertIn('[SURVIVED] #1 ', p.stdout)
        self.assertIn('1 of 2 killed', p.stdout)
        p = self.run_tool('--spec', self.spec, '-q', '--only', '0')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertNotIn('[killed]', p.stdout)

    def test_stats_goes_with_a_spec_check(self):
        self.spec_of(entry(file=self.file, cmd='true'))
        p = self.run_tool('--check-spec', self.spec, '--stats')
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertIn('entries per oracle: cmd 1\n', p.stdout)
        self.assertIn('tests 0 checked, 0 unchecked; filters 0 checked, 0 skipped', p.stdout)
        p = self.run_tool('--spec', self.spec, '--check', '--stats')
        self.assertIn('entries per oracle: cmd 1\n', p.stdout)
        p = self.run_tool('--check-spec', self.spec)
        self.assertNotIn('entries per oracle', p.stdout)
        self.assertEqual(self.run_tool('--spec', self.spec, '--stats').returncode, 2)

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
        self.assertIn('git does not hold where the two sides parted', p.stdout)

    def test_union_leaves_out_what_one_side_of_a_merge_deleted_and_names_it(self):
        def named(names):
            return [entry(why=n) for n in names]

        def git(*args):
            return subprocess.run(['git', '-c', 'user.name=a', '-c', 'user.email=a', *args],
                                  cwd=self.dir.name, capture_output=True, text=True, check=False)

        def commit(names):
            Path(self.spec).write_text('[\n %s\n]\n' % ',\n '.join(map(json.dumps, named(names))))
            git('add', self.spec)
            git('commit', '-qm', names)
        # `gone` are those inside the conflict: the others git took out itself.
        for base, ours, theirs, kept, gone in (
                ('abcdef', 'bcdeX', 'abdefY', 'bdeXY', 'f'),
                ('abc', 'X', 'abcY', 'XY', 'abc'), ('abc', 'abcX', 'Y', 'XY', 'abc'),
                ('ab', 'abX', 'aY', 'aXY', 'b'), ('ab', 'abX', 'abY', 'abXY', '')):
            with self.subTest(ours=ours, theirs=theirs):
                git('init', '-q', '-b', 'main')
                commit(base)
                git('switch', '-qc', 'other')
                commit(theirs)
                git('switch', '-q', 'main')
                commit(ours)
                self.assertEqual(git('merge', 'other').returncode, 1)
                p = self.run_tool('--union', self.spec)
                self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
                self.assertEqual(json.loads(Path(self.spec).read_text()), named(kept))
                self.assertEqual(p.stdout.count('one side deleted, or changed'), len(gone))
                self.assertNotIn('does not hold', p.stdout)
                shutil.rmtree(os.path.join(self.dir.name, '.git'))


    def test_union_of_two_conflicted_specs_changes_neither_and_says_how(self):
        text = '[\n<<<<<<< HEAD\n %s\n=======\n %s\n>>>>>>> other\n]\n' % (
            json.dumps(entry(why='a')), json.dumps(entry(why='b')))
        other = os.path.join(self.dir.name, 'other.json')
        for path in (self.spec, other):
            Path(path).write_text(text)
        p = self.run_tool('--union', self.spec, other)
        self.assertEqual(p.returncode, 2, p.stdout + p.stderr)
        self.assertNotIn('Traceback', p.stderr)
        self.assertIn('%s holds a conflict too: one call for each, --union %s, --union %s\n' % (
            other, self.spec, other), p.stderr)
        self.assertEqual((Path(self.spec).read_text(), Path(other).read_text()), (text, text))


class At(unittest.TestCase):
    """--at REV, with the tool copied into a repository of the test's own."""

    def test_a_mutation_runs_against_the_older_tree(self):
        with tempfile.TemporaryDirectory() as d:
            git = functools.partial(mutate_tree.git, d)
            mutate_tree.make(d)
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
