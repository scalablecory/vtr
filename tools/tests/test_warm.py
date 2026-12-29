"""tools/warm.py, `check.py warm`: which presets it builds, how it shares the jobs, what a failed
one gives, and when a gate names it. The builds are stand-ins."""
import argparse
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import gate  # noqa: E402
import warm  # noqa: E402

DIRS = {'a': 'libraries/x/a', 'b': 'libraries/x/b', 'app': 'examples/app'}
STEPS = {'a': [('tests', 'p'), ('tests', 'q')], 'b': [('tests', 'q')], 'app': [('tests', 'p')]}


class Warm(unittest.TestCase):
    def saved(self, _root, name, data):
        self.record = (name, data)

    def warm(self, component, presets=None, fails=(), **kw):
        """(status, what it prints, [the words of each command, with its jobs])."""
        self.ran = []

        def run(cmd, env, **_):
            preset = cmd[cmd.index('--one') + 1]
            self.ran.append((cmd[3:], env['CMAKE_BUILD_PARALLEL_LEVEL']))
            return subprocess.CompletedProcess(cmd, int(preset in fails), 'said %s\n' % preset, '')
        out = io.StringIO()
        with patch.object(gate, 'gated_dirs',
                          side_effect=lambda names: {n: DIRS.get(n) for n in names}), \
                patch.object(gate, 'component_steps', side_effect=lambda n, d, given, _: [
                    ('tests', p) for p in given.split(',')] if given else STEPS[n]), \
                patch.object(warm.gate_record, 'save', side_effect=self.saved), \
                patch.object(warm.gate_record, 'load', return_value={'z': ['old']}), \
                patch.object(gate, 'presets_with_tests', side_effect=lambda ns, _, given: {
                    n: ','.join(p for _, p in STEPS[n] if p in given.split(','))
                    for n in ns} if given else {}), \
                patch.object(gate, 'PROBE_PRESETS', ('k', 'q')), \
                patch.object(check, 'hosted_components', return_value=set()), \
                patch.object(warm.subprocess, 'run', side_effect=run), \
                patch.dict(warm.os.environ, {'CMAKE_BUILD_PARALLEL_LEVEL': '12'}), \
                contextlib.redirect_stdout(out):
            status = warm.cmd_warm(argparse.Namespace(component=component, presets=presets, **kw))
        return status, out.getvalue(), sorted(self.ran)

    def test_each_preset_is_built_once_with_its_components_and_the_probes(self):
        status, out, ran = self.warm('a,b')
        self.assertEqual((status, ran), (0, [
            (['a', '--one', 'p'], '4'),
            (['a,b', '--one', 'k', '--presets', 'none', '--probe'], '4'),
            (['a,b', '--one', 'q', '--probe'], '4')]))
        self.assertIn('warm: 3 presets, 3 at a time with 4 job(s) each: p, q, k\n', out)
        self.assertIn('[ok] warm k: the probe (', out)
        self.assertTrue(out.endswith('warm a,b: built; tools/check.py gate a,b\n'))

    def test_it_builds_no_more_than_the_gate_of_the_same_steps(self):
        status, out, ran = self.warm('a,b', only='lint,tests,release')
        self.assertEqual((status, ran), (0, [(['a', '--one', 'p'], '6'),
                                             (['a,b', '--one', 'q'], '6')]))
        self.assertTrue(out.endswith(
            'built; tools/check.py gate a,b --only lint,tests,release\n'), out)
        self.assertEqual([words[2] for words, _ in self.warm('a', only='probe')[2]], ['k', 'q'])
        with patch.object(warm.gate_checks, 'PROBE_32_BIT', ('q',)):
            self.assertEqual([words[2] for words, _ in self.warm('a', only='early')[2]], ['q'])
        for only, why in (('lint', 'builds no test and no probe of a'), ('tset', 'tset')):
            status, out, ran = self.warm('a', only=only)
            self.assertEqual((status, ran), (check.DID_NOT_RUN, []))
            self.assertIn(why, out)

    def test_a_number_of_jobs_is_for_all_presets_together(self):
        self.assertIn('2 at a time with 5 job(s) each', self.warm('a,b', presets='p,q', jobs=10)[1])
        self.assertEqual({jobs for _, jobs in self.warm('a,b', jobs=3)[2]}, {'3'})

    def test_no_probe_for_an_application_or_for_given_presets(self):
        self.assertEqual(self.warm('app')[2], [(['app', '--one', 'p'], '12')])
        self.assertEqual(self.warm('a,b', presets='q')[2], [(['a,b', '--one', 'q'], '12')])

    def test_a_component_without_a_test_on_a_given_preset_is_left_out_there(self):
        _, out, ran = self.warm('a,b', presets='p')
        self.assertEqual(ran, [(['a', '--one', 'p'], '12')])
        self.assertIn('[skip] warm b: it has no test on p\n', out)
        self.assertEqual(self.warm('a,b', presets='p,q')[2], [
            (['a', '--one', 'p'], '6'), (['a,b', '--one', 'q'], '6')])

    def test_a_failed_preset_is_shown_and_fails_the_call_after_the_others(self):
        status, out, ran = self.warm('a', fails=('q',))
        self.assertEqual((status, len(ran)), (1, 3))
        self.assertIn('said q\n[FAIL] warm q: a (', out)
        self.assertNotIn('said p', out)
        self.assertEqual(self.record, ('warm.json', {'z': ['old'], 'p': ['a'], 'k': []}))
        self.assertTrue(out.endswith('warm a: FAILED on q\n'))

    def test_an_unknown_component_builds_nothing(self):
        status, out, ran = self.warm('a,nosuch')
        self.assertEqual((status, ran), (check.DID_NOT_RUN, []))
        self.assertIn("no component 'nosuch'", out)

    def test_the_jobs_are_shared(self):
        self.assertEqual([warm.shares(count, {'CMAKE_BUILD_PARALLEL_LEVEL': str(jobs)})
                          for count, jobs in ((8, 32), (8, 12), (2, 12), (8, 7), (8, 3), (1, 2))],
                         [(4, 8), (3, 4), (2, 6), (1, 7), (1, 3), (1, 2)])
        self.assertGreaterEqual(warm.shares(1, {})[1], 1)

    def one(self, tests=('t',), built=True, probes=True, probe=False, names=('a', 'b'), before=()):
        with patch.object(gate, 'build_tests', return_value=(tests, built)) as build, \
                patch.object(warm.gate_record, 'load', return_value={'p': before}), \
                patch.object(warm.gate_record, 'warmed') as noted, \
                patch.object(warm.time, 'monotonic', side_effect=iter(range(0, 999, 7))), \
                patch.object(check, 'build', return_value=probes) as other:
            ok = warm.one('p', list(names), probe)
        self.noted = [c.args[1:] for c in noted.call_args_list]
        return ok, [c.args[1] for c in build.call_args_list], other.call_count

    def test_what_a_build_from_nothing_took_is_noted(self):
        self.one()
        self.assertEqual(self.noted, [('p', 'a', 7), ('p', 'b', 7)])
        self.one(before=['a'])  # a second build of a takes no time
        self.assertEqual(self.noted, [('p', 'b', 7)])
        for bad in ({'tests': None}, {'built': False}):
            self.one(**bad)
            self.assertEqual(self.noted, [])

    def test_what_was_built_for_others_is_said_with_its_time_and_the_reason(self):
        after = {'vtr/a/a_test': (0, 1000, '9'), 'vtr/a/CMakeFiles/a_test.dir/t.o': (0, 5000, '9'),
                 'vtr/b-c/CMakeFiles/vtr_b_c.dir/src/x.o': (0, 60000, '9'),
                 'vtr/b-c/libvtr_b_c.a': (0, 1000, '9'), 'vtr/b-c/peer': (0, 2000, '9'),
                 'vtr/old/libvtr_old.a': (0, 90000, '1'), 'tools/x.o': (0, 31000, '9')}
        before = {'vtr/old/libvtr_old.a': (0, 90000, '1'), 'vtr/a/a_test': (0, 1000, '8')}
        self.assertEqual(warm.for_others(before, after, ['a'], False), (
            '4 of 6 build steps, 94 % of their time, were of others, for the tests: libraries that '
            'they link: b-c 61.0 s; programs and generated files: tools 31.0 s, b-c 2.0 s'))
        self.assertIn(' of others, for the tests and the probe: ',
                      warm.for_others(before, after, ['a'], True))
        self.assertIn(' of others, for the probe: ', warm.for_others(before, after, [], True))
        self.assertIsNone(warm.for_others(before, after, ['a', 'b-c', 'tools'], False))
        self.assertIsNone(warm.for_others(after, after, ['a'], False))
        many = {'vtr/n%d/libx.a' % i: (0, 1000 * i, '9') for i in range(1, 8)}
        self.assertTrue(warm.for_others({}, many, ['a'], False).endswith(
            ': n7 7.0 s, n6 6.0 s, n5 5.0 s, n4 4.0 s, n3 3.0 s and 2 more, 3.0 s'))

    def test_the_times_are_those_of_ninjas_log(self):
        with tempfile.TemporaryDirectory() as root, patch.object(check, 'ROOT', root):
            self.assertEqual(warm.built('p'), {})
            log = Path(root, 'build/p/.ninja_log')
            log.parent.mkdir(parents=True)
            log.write_text('# ninja log v5\n1\t2\t3\tvtr/a/x.o\tff\n1\t9\t3\t/r/build.ninja\tfe\n'
                           '4\t6\t7\tvtr/a/x.o\tff\n')
            self.assertEqual(warm.built('p'), {'vtr/a/x.o': (4, 6, '7')})

    def test_it_follows_the_line_of_its_preset(self):
        trees = {'p': [{}, {'vtr/z/libvtr_z.a': (0, 3000, '1')}]}
        with patch.object(warm, 'built', side_effect=lambda p: trees.get(p, [{}, {}]).pop(0)):
            out = self.warm('a', presets='p')[1]
        self.assertRegex(out, r'\[ok\] warm p: a \(.*\)\n    1 of 1 build steps, 100 % of their '
                         'time, were of others, for the tests: libraries that they link: z 3.0 s\n')

    def test_one_preset(self):
        self.assertEqual(self.one(), (True, ['a', 'b'], 0))
        self.assertEqual(self.one(tests=None), (False, ['a', 'b'], 0))
        self.assertEqual(self.one(built=False), (False, ['a', 'b'], 0))
        self.assertEqual(self.one(probe=True, names=()), (True, [], 1))
        self.assertEqual(self.one(probe=True, probes=False), (False, ['a', 'b'], 1))

    def test_a_gate_names_it_when_two_presets_were_never_tested_here(self):
        each = {'a': ['tests p a', 'tests q a', 'release a'], 'b': ['tests q b']}
        times, built = SimpleNamespace(own={}, likely=lambda steps: 40 * len(steps)), {}
        with patch.object(warm.gate_record, 'load', side_effect=lambda *_: built):
            self.assertEqual(warm.note(times, each), (
                '[note] p, q may still have to be built, one after another, likely 2 min 00 s of '
                'the estimate with their first tests: side by side with tools/check.py warm a,b'))
            times.likely = lambda _: 0
            self.assertIn(', which nobody timed and the estimate does not have: ',
                          warm.note(times, each))
            more = warm.options(argparse.Namespace(only='tests', presets='p,q'))
            self.assertTrue(warm.note(times, each, more).endswith(
                'tools/check.py warm a,b --only tests --presets p,q'))
            built['q'] = ['a']  # not b
            self.assertIn(' p, q may ', warm.note(times, each))
            built['q'] = ['a', 'b']
            self.assertIsNone(warm.note(times, each))
            built.clear()
            times.own = {'tests q a': [1], 'tests q b': [1]}
            self.assertIsNone(warm.note(times, each))


if __name__ == '__main__':
    unittest.main()
