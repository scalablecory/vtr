"""tools/gate_progress.py, tools/ctest_out.py and what `check.py gate` does with them: where a
gate stops, the steps it says did not run, a line as each step starts, the failed tests by
name, each preset's build and test time. Mutations: tools/tests/gate_progress_mutations.json."""
import argparse
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check  # noqa: E402
import ctest_out  # noqa: E402
import gate  # noqa: E402
import gate_fakes  # noqa: E402
import gate_progress  # noqa: E402

gate.deps_passed.passed = lambda root: None  # not what ran in this checkout
CARELESS_NAMES = gate.gate_checks.careless_names
WITH_USERS = gate.gate_checks.with_users
DIRS = {'core': 'libraries/core/core', 'tcp': 'libraries/net/tcp'}
PASSED = '1/1 Test #1: a_test ....   Passed    0.50 sec\n100% tests passed, 0 tests failed ' \
         'out of 1\n'
FAILED = ('1/2 Test #1: a_test ....***Failed    0.50 sec\n50% tests passed, 1 tests failed out '
          'of 2\n\nThe following tests FAILED:\n\t  1 - a_test (Failed)\n')


class Gate(gate_fakes.Alone):
    """cmd_gate with every command a fake: `failing` names those that fail (`lint`, `deps`,
    a gate_script label, `build PRESET`, `configure PRESET`, `tests PRESET`)."""

    def run_gate(self, *failing, names='tcp', skip=None, unbuilt=(), **kw):
        args = argparse.Namespace(component=names, presets='p1,p2', base='main', no_fix=True,
                                  only=None, keep_going=False)
        vars(args).update(kw)
        self.ran = ran = []

        def does(label, result=None, no=None):
            ran.append(label)
            return no if label in failing else result

        def run(cmd, log, **_):
            if cmd[0] == 'ctest':
                ok = 'tests ' + cmd[2] not in failing
                ran.append('tests ' + cmd[2])
                return (0, PASSED, 2.0) if ok else (8, FAILED, 2.0)
            return 0, '', 0.0
        out = io.StringIO()
        with patch.object(check, 'cmd_lint', side_effect=lambda a: does('lint', 0, 1)), \
                patch.object(check, 'component_dir', side_effect=lambda name, root=None: (
                    DIRS.get(name))), \
                patch.object(gate, 'gate_script', side_effect=lambda label, cmd: does(
                    label, True, False)), \
                patch.object(check, 'ensure_configured', side_effect=lambda p: 'configure ' + p
                             not in failing), \
                patch.object(check, 'hosted_components', return_value=set()), \
                patch.object(check, 'drop_foreign_cache'), \
                patch.object(check, 'component_tests', side_effect=lambda p, n, **_: (
                    [('a_test', '/b/a_test', [])], p not in unbuilt)), \
                patch.object(check, 'build', side_effect=lambda p, t: does(
                    'build ' + p, True, False)), \
                patch.object(check, 'run', side_effect=run), \
                patch.object(gate, 'changed_since_main', return_value=set()), \
                patch.object(gate, 'standalone_skip', return_value=skip), \
                patch.object(gate.gate_reach, 'own_work', return_value=None), \
                contextlib.redirect_stdout(out):
            status = gate.cmd_gate(args)
        return status, out.getvalue().splitlines()

    # Its release check, as the 32-bit probes, is precheck's.
    TCP = ['build p1', 'tests p1', 'build p2', 'tests p2',
           'standalone configure tcp', 'standalone build tcp', 'standalone tests tcp']
    LEFT = [p for p in gate.PROBE_PRESETS if p not in gate.gate_checks.PROBE_32_BIT]  # by precheck
    PROBES = ['build ' + p for p in LEFT]

    def test_a_passing_gate_runs_every_step_and_names_none_as_not_run(self):
        status, out = self.run_gate()
        self.assertEqual((status, self.ran), (0, ['lint', 'deps'] + self.TCP + self.PROBES))
        self.assertIn('all steps passed', out[-1])
        self.assertNotIn('NOT RUN', '\n'.join(out))

    def careless(self, failing='none', changed='examples/a.cpp', **args):
        """run_gate() of tcp with that file changed, and the command of its careless step."""
        with patch.object(gate.gate_checks, 'careless_names', wraps=lambda names, dirs, _: (
                CARELESS_NAMES(names, dirs, {dirs['tcp'] + '/' + changed}))):
            return self.run_gate(failing, **args)

    def test_a_changed_example_is_run_carelessly_before_the_tests(self):
        status, out = self.careless()
        self.assertEqual((status, self.ran),
                         (0, ['lint', 'deps', 'careless'] + self.TCP + self.PROBES))
        self.assertNotIn('[skip] careless', '\n'.join(out))
        for changed in ('tests/a.cpp', 'examples.md'):
            status, out = self.careless(changed=changed)
            self.assertEqual((status, 'careless' in self.ran), (0, False))
            self.assertIn('[skip] careless: no example of a library or driver here changed since '
                          'main', out)

    def test_a_careless_fault_fails_the_gate_and_stops_nothing(self):
        status, out = self.careless('careless')
        self.assertEqual((status, out[-1]), (1, 'gate tcp: FAILED. Failed: careless'))
        self.assertIn('gate tcp: careless failed (shared by all)', out)
        self.assertEqual(self.ran[-len(self.PROBES):], self.PROBES)
        status, out = self.careless('careless', only='careless')
        self.assertEqual((status, self.ran), (1, ['careless']))
        self.assertEqual(self.careless(only='careless')[0], 0)
        self.careless(only='lint')
        self.assertEqual(self.ran, ['lint'])
        status, out = self.careless('lint')  # not after a gate has stopped
        self.assertEqual((status, self.ran), (1, ['lint']))
        self.assertIn('NOT RUN: deps, careless, tests p1', out[-2])

    def test_a_new_public_header_is_compiled_beside_every_library_s(self):
        self.new_headers.return_value = ['libraries/net/tcp/include/vtr/tcp/new.hpp']
        with patch.object(check, 'ensure_configured', return_value=True):
            status, out = self.run_gate()
        self.assertEqual((status, self.ran),
                         (0, ['lint', 'deps'] + self.TCP + ['consumer'] + self.PROBES))
        self.assertNotIn('[skip] consumer', '\n'.join(out))
        status, out = self.run_gate('consumer')
        self.assertEqual((status, out[-1]), (1, 'gate tcp: FAILED. Failed: consumer'))
        self.assertIn('gate tcp: consumer failed (shared by all)', out)
        self.assertEqual(self.run_gate('consumer', only='consumer')[0], 1)
        self.new_headers.return_value = []
        _, out = self.run_gate()
        self.assertNotIn('consumer', self.ran)
        self.assertIn('[skip] consumer: no public header here is new since main', out)
        self.new_headers.reset_mock()
        self.run_gate(only='lint')
        self.new_headers.assert_not_called()

    def test_the_users_of_a_changed_component_are_compiled_and_priced(self):
        self.with_users.return_value = ['tcp']
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(sys, 'argv', ['check.py', 'gate', 'tcp']), \
                patch.object(gate.gate_checks.header_users, 'takes',
                             return_value=(400, 500, 600)) as takes:
            status, out = self.run_gate()
            self.assertEqual((status, self.ran), (
                0, ['lint', 'deps'] + self.TCP + ['users'] + self.PROBES))
            self.assertEqual(takes.call_args.args[0], {'tcp': DIRS['tcp']})
            self.assertEqual(self.run_gate('users', only='users')[0], 1)
            out = self.run_gate(only='users', price=True)[1]
            self.assertIn('estimate: likely 8 min 20 s (6 min 40 s to 10 min 00 s) for 1 steps',
                          out)
            takes.return_value = (1000, 1300, 1400)  # the price of the gate holds it
            status, out = self.run_gate(only='users')
        self.assertEqual((status, self.ran), (check.DID_NOT_RUN, []))
        self.with_users.return_value = []
        self.assertIn('[skip] users: no code under include/ or src/ here changed',
                      self.run_gate()[1])

    def test_whose_users_are_looked_at_and_what_they_say_is_shown(self):
        dirs = {'a': 'libraries/net/a', 'ab': 'libraries/net/ab', 'd': 'hal/d',
                'app': 'examples/app'}
        self.assertEqual(WITH_USERS(list(dirs), dirs, {
            'libraries/net/ab/src/x.cpp', 'hal/d/include/vtr/d.hpp', 'libraries/net/a/README.md',
            'libraries/net/a/tests/x.cpp', 'examples/app/src/x.cpp'}), ['ab', 'd'])
        self.assertEqual(WITH_USERS(list(dirs), dirs, None), [])
        said = '$ x\n[note] users: not run, on kvm: a_qemu\n[ok] sweep\n'
        with patch.object(check, 'run', return_value=(0, said, 1.0)), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertTrue(gate.gate_script('users', ['x']))
        self.assertIn('\n[note] users: not run, on kvm: a_qemu\n', out.getvalue())

    def test_the_tests_of_a_changed_model_on_other_presets_run(self):
        self.model_tests.return_value = [('kvm', ['a_qemu'])]
        status, out = self.run_gate()
        self.assertEqual((status, self.ran),
                         (0, ['lint', 'deps'] + self.TCP + ['models kvm'] + self.PROBES))
        self.assertEqual(self.model_tests.call_args.args[3], {'p1', 'p2'})
        status, out = self.run_gate('models kvm')
        self.assertEqual(status, 1)
        self.assertIn('gate tcp: models failed (shared by all)', out)
        self.model_tests.return_value = []
        self.assertIn('[skip] models: no testing/ header here changed',
                      '\n'.join(self.run_gate()[1]))

    def test_the_sizes_of_others_with_the_change_in_them_are_compared(self):
        self.size_steps.return_value = {'p1': (['a_cost_runs'], []), 'p2': (['b_frames'], ['c'])}
        status, out = self.run_gate()
        self.assertEqual((status, self.ran), (
            0, ['lint', 'deps'] + self.TCP + ['sizes p1', 'sizes p2'] + self.PROBES))
        self.assertEqual(self.size_steps.call_args.args[3], {'p1', 'p2'})
        self.assertIn('sizes p2: 1 of 2 tests', '\n'.join(out))
        status, out = self.run_gate('sizes p1')
        self.assertEqual((status, self.ran.count('sizes p2')), (1, 1))
        self.assertIn('gate tcp: sizes failed (shared by all)', out)
        self.assertEqual(self.run_gate(only='sizes')[0], 0)
        self.assertEqual((self.ran, self.size_steps.call_args.args[3]),
                         (['sizes p1', 'sizes p2'], {'p1', 'p2'}))
        self.size_steps.return_value = {}
        self.assertIn('[skip] sizes: ', '\n'.join(self.run_gate()[1]))

    def test_no_more_tests_of_a_model_run_than_a_gate_has_time_for(self):
        most, ran = gate.gate_checks.MODEL_TESTS, []
        tests = [('p', ['t%d' % i for i in range(most - 1)]), ('q', ['u', 'v', 'w']), ('r', ['x'])]
        with patch.object(gate, 'gate_script', side_effect=lambda label, cmd: ran.append(
                (label, cmd[3:])) or label != 'models p'), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertFalse(gate.gate_checks.models(tests))
        self.assertEqual(ran, [('models p', [','.join(tests[0][1]), '-p', 'p']),
                               ('models q', ['u', '-p', 'q'])])
        self.assertIn('2 of 3 tests of q ', out.getvalue())
        self.assertIn(': tools/check.py test -p q v,w\n', out.getvalue())
        self.assertIn(': tools/check.py test -p r x\n', out.getvalue())

    def test_a_gate_of_given_presets_leaves_out_a_component_without_a_test_there(self):
        self.given.return_value = {'core': 'p1', 'tcp': ''}
        status, out = self.run_gate(names='core,tcp', only='tests')
        self.assertEqual((status, self.ran), (0, ['build p1', 'tests p1']), out)
        self.assertIn('[skip] tests core: it has no test on p2', out)
        self.assertIn('[skip] tests tcp: it has no test on p1,p2', out)
        self.assertIn('gate core: its steps passed', out)
        self.assertIn('gate tcp: NOT TESTED, it has no test on p1,p2', out)
        self.given.return_value = {}  # none of them has any: it is a wrong call, and fails
        self.assertEqual(self.run_gate(names='core,tcp', only='tests')[0], 0)
        self.assertEqual(self.ran, ['build p1', 'tests p1', 'build p2', 'tests p2'] * 2)

    def test_whose_examples_are_run_carelessly(self):
        dirs = {'a': 'libraries/net/a', 'ab': 'libraries/net/ab', 'd': 'hal/d',
                'p': 'platforms/p', 'app': 'examples/app'}
        changed = {d + '/examples/x.cpp' for n, d in dirs.items() if n != 'a'}
        self.assertEqual(CARELESS_NAMES(list(dirs), dirs, changed), ['ab', 'd'])
        self.assertEqual(CARELESS_NAMES(list(dirs), dirs, None), [])

    def test_the_command_of_the_careless_step(self):
        with patch.object(gate.gate_checks.merge_base, 'with_main', return_value=('b5e', 'm')), \
                patch.object(check, 'ensure_configured', return_value=True) as configured, \
                patch.object(gate, 'gate_script', return_value=False) as script:
            self.assertFalse(gate.gate_checks.careless(['a', 'b']))
            configured.assert_called_once_with('linux-gcc')
            self.assertEqual(script.call_args.args[1][1:], [
                'tools/usage/careless.py', '--component', 'a,b', '--since', 'b5e', '--bad',
                '--seconds', '100'])
            configured.return_value = False
            script.reset_mock()
            self.assertFalse(gate.gate_checks.careless(['a']))
            script.assert_not_called()

    def test_what_no_time_was_left_for_is_said_by_a_gate_that_passed(self):
        said = '$ x\ncareless: not tried, no time was left after 50 s: a\ncareless: 0 bad\n'
        with patch.object(check, 'run', return_value=(0, said, 1.0)), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertTrue(gate.gate_script('careless', ['x']))
        self.assertIn('\ncareless: not tried, no time was left after 50 s: a\n', out.getvalue())
        self.assertNotIn('0 bad', out.getvalue())

    def test_mutation_entries_that_did_not_run_fail_the_gate_before_its_minutes(self):
        self.unjudged.side_effect = lambda mark: [mark + ' 2 entries', '    a command']
        status, out = self.run_gate()
        self.assertEqual((status, self.ran), (1, []))
        self.prechecks.assert_not_called()
        self.assertIn('[FAIL] 2 entries\n    a command', '\n'.join(out))
        self.assertEqual(out[-1], 'gate tcp: FAILED at mutation entries that did not run; fix it '
                                  'and run the gate again. Failed: mutation entries: 2 entries')
        status, out = self.run_gate(keep_going=True)
        self.assertEqual(status, 1)
        self.assertIn('tests p2', self.ran)
        self.assertIn('gate tcp: the mutation entries, named above, failed (shared by all)', out)

    def test_with_only_they_are_a_note_before_the_last_line(self):
        self.unjudged.side_effect = lambda mark: [mark + ' 2 entries']
        status, out = self.run_gate(only='lint,tests')
        self.assertEqual((status, out[-2]), (0, '[note] 2 entries'))
        self.assertIn('the steps lint, tests passed', out[-1])
        self.assertNotIn('[note] 2 entries', self.run_gate('lint', only='lint,tests')[1])

    def test_entries_that_cannot_run_here_stop_nothing(self):
        self.unjudged.side_effect = lambda mark: ['[note] 2 entries skip here']
        status, out = self.run_gate()
        self.assertEqual(status, 0)
        self.assertEqual(out.count('[note] 2 entries skip here'), 1)

    def test_entries_that_passed_at_older_code_are_counted_when_the_tests_passed(self):
        self.older.return_value = ['[note] 3 are old', '    a command']
        for asked, said in (({}, True), ({'only': 'tests'}, True), ({'only': 'lint'}, False)):
            status, out = self.run_gate(**asked)
            self.assertEqual((status, out[-3:-1] == self.older.return_value), (0, said), out)
        self.assertNotIn('    a command', self.run_gate('tests p1')[1])

    def test_how_far_main_is_ahead_comes_before_the_first_step(self):
        self.behind.return_value = 'main is 3 ahead'
        self.assertEqual(self.run_gate()[1][0], 'main is 3 ahead')

    def test_a_lint_failure_stops_it_before_deps_and_the_builds(self):
        status, out = self.run_gate('lint')
        self.assertEqual((status, self.ran), (1, ['lint']))
        self.assertEqual(out[-3:], [
            'gate tcp: lint failed (shared by all)',
            'gate tcp: NOT RUN: deps, tests p1 tcp, tests p2 tcp, standalone tcp, '
            + ', '.join('link probe ' + p for p in self.LEFT)
            + ' (--keep-going runs every step, whatever fails)',
            'gate tcp: FAILED at lint; fix it and run the gate again'])

    def test_what_precheck_finds_stops_it_before_clang_tidy(self):
        self.prechecks.return_value = ['docs', 'link probe qemu-riscv32']
        status, out = self.run_gate()
        self.assertEqual((status, self.ran), (1, []))
        self.assertIn('NOT RUN: lint, deps, tests p1 tcp', out[-2])
        self.assertEqual(out[-1], 'gate tcp: FAILED at precheck (docs, link probe qemu-riscv32); '
                                  'fix it and run the gate again')
        # With --keep-going the rest runs, nothing precheck ran runs again, and the gate fails.
        status, out = self.run_gate(keep_going=True)
        self.assertEqual((status, out[-1]), (1, 'gate tcp: FAILED. Failed: precheck'))
        self.assertIn('gate tcp: precheck failed (shared by all)', out)
        self.assertEqual(self.ran, ['lint', 'deps'] + self.TCP + self.PROBES)

    def test_a_check_of_seconds_that_fails_ends_the_gate_with_keep_going_too(self):
        def prechecks(*args):
            looked = args[-1]
            self.assertTrue(looked.ends)
            looked.ended = True
            return ['boards']
        self.prechecks.side_effect = prechecks
        status, out = self.run_gate(keep_going=True)
        self.assertEqual((status, self.ran), (1, []))
        self.assertIn(' (what a check of seconds finds ends a gate, with --keep-going too)',
                      out[-2])
        self.assertIn('gate tcp: FAILED at precheck (boards); fix it', out[-1])

    def test_only_some_steps_run_no_precheck(self):
        self.run_gate(only='lint')
        self.prechecks.assert_not_called()

    def test_deps_stops_it_and_the_rest_is_named(self):
        status, out = self.run_gate('deps', only='deps,release')
        self.assertEqual((status, self.ran), (1, ['deps']))
        self.assertIn('gate tcp: NOT RUN: release tcp (--keep', out[-2])
        self.assertEqual(out[-1], 'gate tcp: FAILED at deps; fix it and run the gate again')

    def test_the_first_failed_build_stops_it(self):
        for failing, unbuilt in (('build p1', ()), ('configure p1', ()), ('none', ('p1',))):
            status, out = self.run_gate(failing, unbuilt=unbuilt)
            self.assertEqual(status, 1)
            self.assertNotIn('tests p1', self.ran)
            self.assertNotIn('build p2', self.ran)
            self.assertIn('NOT RUN: tests p2 tcp, standalone tcp, link', out[-2])
            self.assertEqual(out[-1], 'gate tcp: FAILED at its first failed build (p1 tcp); '
                                      'fix it and run the gate again. Failed: tests p1 tcp')

    def test_a_failed_test_or_release_check_stops_nothing(self):
        status, out = self.run_gate('tests p1', 'standalone tests tcp')
        self.assertEqual((status, self.ran), (1, ['lint', 'deps'] + self.TCP + self.PROBES))
        self.assertEqual(out[-1], 'gate tcp: FAILED. Failed: p1 a_test; standalone tcp')
        self.assertNotIn('NOT RUN', '\n'.join(out))
        # Named by --only, the release check is a step of the component's own.
        status, out = self.run_gate('release tcp', only='release,standalone')
        self.assertEqual((status, self.ran), (1, ['release tcp'] + self.TCP[4:]))
        self.assertEqual(out[-1], 'gate tcp: FAILED. Failed: release tcp')

    def test_a_failed_standalone_build_and_a_failed_probe_stop_it(self):
        for step in ('configure', 'build'):
            status, out = self.run_gate('standalone %s tcp' % step)
            self.assertEqual(self.ran[-1], 'standalone %s tcp' % step)
            self.assertIn('first failed build (standalone tcp)', out[-1])
        status, out = self.run_gate('build qemu-aarch64')
        self.assertEqual((status, self.ran[-1]), (1, 'build qemu-aarch64'))
        self.assertIn('NOT RUN: link probe qemu-aarch64-kernel (--keep', out[-2])
        self.assertIn('first failed build (the link probe on qemu-aarch64)', out[-1])

    def test_the_last_step_s_failure_leaves_nothing_to_name(self):
        status, out = self.run_gate('build ' + self.LEFT[-1])
        self.assertEqual(status, 1)
        self.assertNotIn('NOT RUN', '\n'.join(out))
        self.assertIn('FAILED at', out[-1])

    def test_keep_going_runs_every_step_and_fails(self):
        for one, named in {
                'lint': 'lint', 'deps': 'deps', 'build p1': 'tests p1 tcp',
                'configure p1': 'tests p1 tcp', 'standalone build tcp': 'standalone tcp',
                'build qemu-aarch64': 'link probe qemu-aarch64'}.items():
            status, out = self.run_gate(one, keep_going=True)
            self.assertEqual((status, out[-1]), (1, 'gate tcp: FAILED. Failed: ' + named))
            self.assertIn('build p2', self.ran)
            self.assertEqual(self.ran[-1], self.PROBES[-1])
        self.assertIn('gate tcp: deps failed (shared by all)',
                      self.run_gate('deps', keep_going=True)[1])

    def test_a_release_check_without_a_configured_preset_fails(self):
        status, out = self.run_gate('configure linux-gcc', only='release')
        self.assertEqual((status, self.ran), (1, []))
        self.assertIn('FAILED at its first failed build (linux-gcc tcp)', out[-1])

    def test_a_component_it_did_not_reach_is_not_called_passed(self):
        status, out = self.run_gate('build p2', names='core,tcp')
        self.assertEqual(status, 1)
        self.assertIn('gate core: FAILED (tests p2)', out)
        self.assertIn('gate tcp: NOT RUN', out)
        self.assertNotIn('its steps passed', '\n'.join(out))

    def test_a_line_as_each_step_starts(self):
        out = self.run_gate(skip='nothing changed', only='tests,release,standalone')[1]
        steps = [line for line in out if line.startswith('[run]')]
        self.assertEqual([s.partition(', ')[0] for s in steps],
                         ['[run] tests p1 tcp (step 1 of 4', '[run] tests p2 tcp (step 2 of 4',
                          '[run] release tcp (step 3 of 4'])

    def test_the_failed_tests_come_first_and_the_times_last(self):
        out = self.run_gate('tests p1', only='tests')[1]
        failed = next(i for i, line in enumerate(out) if line.startswith('[FAIL] tests p1'))
        self.assertEqual(out[failed + 1], '    failed tests: a_test')
        self.assertIn('time p1: build 0.0 s, tests 2.0 s', out)
        self.assertIn('time p2: build 0.0 s, tests 2.0 s', out)
        self.assertTrue(any(line.startswith('slowest steps: tests p') for line in out), out)

    def test_the_option_reaches_the_gate(self):
        for option, want in (([], False), (['-k'], True), (['--keep-going'], True)):
            with patch.object(sys, 'argv', ['check.py', 'gate', 'tcp'] + option), \
                    patch('mutate.held.refusal', return_value=None), \
                    patch.object(gate, 'cmd_gate', return_value=0) as cmd:
                check.main()
            self.assertEqual(cmd.call_args.args[0].keep_going, want)


class Progress(unittest.TestCase):
    def progress(self, *plan, **kw):
        self.clock = 0.0
        return gate_progress.Progress(plan, now=lambda: self.clock, **kw)

    def test_a_step_lasts_until_the_next_starts(self):
        p = self.progress('a', 'b', 'c')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            for step, secs in (('a', 5), ('b', 200), ('c', 7)):
                p.start(step)
                self.clock += secs
        self.assertEqual(out.getvalue().splitlines(), [
            '[run] a (step 1 of 3, 0.0 s in)', '[run] b (step 2 of 3, 5.0 s in)',
            '[run] c (step 3 of 3, 3 min 25 s in)'])
        p.spent('p1', 3.0, 1.0)
        p.spent('p1', 2.0, 130.0)
        self.assertEqual(p.summary(2), [
            'time p1: build 5.0 s, tests 2 min 11 s',
            'slowest steps: b 3 min 20 s, c 7.0 s; 3 min 32 s in all'])

    def test_a_step_left_out_with_a_reason_is_not_counted(self):
        p = self.progress('a', 'b')
        p.leave_out('a')
        p.leave_out('never planned')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            p.start('b')
        self.assertIn('[run] b (step 1 of 1, ', out.getvalue())

    def test_a_start_line_is_out_before_the_step_ends(self):
        # A gate's output is a file someone reads while it runs.
        text = ("import sys, time; sys.path.insert(0, %r); import gate_progress\n"
                "gate_progress.Progress(['a']).start('a'); time.sleep(30)\n"
                % str(Path(gate_progress.__file__).parent))
        p = subprocess.Popen([sys.executable, '-c', text], stdout=subprocess.PIPE, text=True)
        try:
            with patch.object(sys, 'stdout', io.StringIO()):
                import select
                ready = select.select([p.stdout], [], [], 10)[0]
        finally:
            p.kill()
            out = p.communicate()[0]
        self.assertTrue(ready)
        self.assertIn('[run] a', out)


class CtestOut(unittest.TestCase):
    TESTS = {'fails': 'exit 1', 'killed': 'kill -9 $$', 'asked': 'kill -15 $$',
             'segv': 'kill -11 $$', 'aborted': 'kill -6 $$', 'bus': 'kill -7 $$',
             'fpe': 'kill -8 $$', 'ill': 'kill -4 $$', 'int': 'kill -2 $$',
             'trap': 'kill -5 $$', 'slow': 'exec sleep 20', 'passes': 'true',
             'quotes': 'printf "The following tests FAILED:\\n\\t  9 - other (Failed)\\n"'}

    def test_ctest_s_own_list_is_read_with_the_signals(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CTestTestfile.cmake').write_text(''.join(
                'add_test(%s "/bin/sh" "-c" [[%s]])\n' % t for t in self.TESTS.items()) +
                'set_tests_properties(slow PROPERTIES TIMEOUT 1)\n'
                'set_tests_properties(fails PROPERTIES LABELS "net;tcp")\n')
            out = subprocess.run(['ctest', '-V', '-j4'], cwd=d, text=True, timeout=60,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT).stdout
        self.assertEqual(dict(ctest_out.failed_tests(out)), {
            'fails': 'Failed', 'killed': 'SIGKILL', 'asked': 'SIGTERM', 'segv': 'SIGSEGV',
            'aborted': 'SIGABRT', 'bus': 'SIGBUS', 'fpe': 'SIGFPE', 'ill': 'SIGILL',
            'int': 'SIGINT', 'trap': 'SIGTRAP', 'slow': 'Timeout'})

    def test_the_line_names_the_first_and_counts_the_rest(self):
        text = 'The following tests FAILED:\n' + ''.join(
            '\t%3d - t%d (%s)\n' % (n, n, 'Failed' if n else 'SEGFAULT') for n in range(4))
        self.assertEqual(ctest_out.failed_line(text), 'failed tests: t0 (SIGSEGV), t1, t2, t3')
        self.assertEqual(ctest_out.failed_line(text, 2),
                         'failed tests: t0 (SIGSEGV), t1, and 2 more')
        self.assertIsNone(ctest_out.failed_line('100% tests passed\n'))

    def test_only_a_signal_is_one(self):
        self.assertEqual([ctest_out.signal_of(w) for w in ('SIGSEGV', 'Failed', 'Timeout')],
                         ['SIGSEGV', None, None])


if __name__ == '__main__':
    unittest.main()
