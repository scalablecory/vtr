"""tools/ci/run.py's linux-gcc-dependents stage and the last line's shares (stage_shared),
tools/ci/dependents.py's choice of the groups that fit, and tools/ci/cost.py's prices, on
fixture graphs, logs and trees.
The stage runs under main(), so its verdict line is the tier's; every program it would
run (ctest, ninja, the build) is faked. Mutations: tools/tests/ci_dependents_mutations.json."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location('ci_dependents_subject', ROOT / 'tools/ci/run.py')
run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(run)
dependents, cost = run.dependents, run.cost
REAL_TIDY_BASE, REAL_RECORD = run.tidy_base, run.record_tidy_base

MANIFEST = [  # manifest order: every dependency before its dependents
    {'name': 'core', 'dir': 'libraries/core/core', 'deps': []},
    {'name': 'zlib', 'dir': 'libraries/core/zlib', 'deps': []},
    {'name': 'tcp', 'dir': 'libraries/net/tcp', 'deps': ['core']},
    {'name': 'http', 'dir': 'libraries/net/http', 'deps': ['tcp', 'zlib']},
    {'name': 'dns', 'dir': 'libraries/net/dns', 'deps': ['core']},  # after http, nearer core
]


class Graph(unittest.TestCase):
    def test_distance_is_the_shortest_path_up_the_reverse_dependencies(self):
        self.assertEqual(dependents.reverse_distances(MANIFEST, {'core'}),
                         {'core': 0, 'tcp': 1, 'http': 2, 'dns': 1})
        # Through either changed component, the nearer one counts.
        self.assertEqual(dependents.reverse_distances(MANIFEST, {'core', 'zlib'}),
                         {'core': 0, 'zlib': 0, 'tcp': 1, 'http': 1, 'dns': 1})
        self.assertEqual(dependents.reverse_distances(MANIFEST, {'http'}), {'http': 0})

    def test_a_test_belongs_to_the_deepest_component_else_its_application(self):
        comps = ['libraries/net/http', 'libraries/net/http/sub']
        self.assertEqual(dependents.owner('libraries/net/http/sub/tests', comps),
                         'libraries/net/http/sub')
        self.assertEqual(dependents.owner('libraries/net/http', comps), 'libraries/net/http')
        self.assertEqual(dependents.owner('libraries/net/httpx', comps), 'libraries/net')
        self.assertEqual(dependents.owner('examples/web-app/sim', comps), 'examples/web-app')
        self.assertEqual(dependents.owner('.', comps), '.')

    def candidates(self, changed, tree_wide=False, uses=lambda app, dirs: True):
        groups = ['examples/b', 'libraries/net/http', 'examples/a', 'libraries/net/tcp',
                  'libraries/core/core', 'libraries/core/zlib', 'libraries/net/dns']
        manifest = [dict(c, dir='/r/' + c['dir']) for c in MANIFEST]
        return dependents.candidates(groups, manifest, '/r', changed, tree_wide, uses)

    def test_dependents_come_nearest_first_then_the_applications(self):
        # dns, one step from core, before http, two steps, though the manifest lists it later.
        self.assertEqual(self.candidates({'core'}), [
            'libraries/net/tcp', 'libraries/net/dns', 'libraries/net/http', 'examples/a',
            'examples/b'])
        # zlib's nearest dependent is http; the changed component itself is not listed.
        self.assertEqual(self.candidates({'zlib'}),
                         ['libraries/net/http', 'examples/a', 'examples/b'])

    def test_an_application_is_a_dependent_only_when_its_build_names_one(self):
        seen = []

        def uses(app, dirs):
            seen.append((app, sorted(dirs)))
            return app == 'examples/b'
        self.assertEqual(self.candidates({'zlib'}, uses=uses), ['libraries/net/http',
                                                               'examples/b'])
        self.assertEqual(seen[0], ('examples/a', ['/r/libraries/core/zlib',
                                                  '/r/libraries/net/http']))

    def test_after_a_tree_wide_change_every_group_comes_in_manifest_order(self):
        self.assertEqual(self.candidates(set(), tree_wide=True, uses=lambda a, d: False), [
            'libraries/core/core', 'libraries/core/zlib', 'libraries/net/tcp',
            'libraries/net/http', 'libraries/net/dns', 'examples/a', 'examples/b'])

    def test_a_command_names_a_directory_by_a_path_under_it(self):
        self.assertTrue(dependents.mentions(['g++ -I/r/lib/tcp/include -c x.cpp'], ['/r/lib/tcp']))
        self.assertFalse(dependents.mentions(['g++ -I/r/lib/tcpx/include'], ['/r/lib/tcp']))


class Choose(unittest.TestCase):
    """dependents.choose on one job, so a prediction is MARGIN * (build + tests)."""

    def choose(self, order, work, prices, available):
        return dependents.choose(order, work, prices, available, jobs=1, margin=2,
                                 round_cost=10)

    def test_what_fits_is_taken_and_a_later_smaller_group_after_one_that_does_not(self):
        work = {'a': (['ca'], [5]), 'big': (['cb'], [5]), 'c': (['cc'], [5])}
        prices = {'ca': 20, 'cb': 100, 'cc': 10}
        # a: 10 + 2 * 25 = 60; a+big: 10 + 2 * 130; a+c: 10 + 2 * (30 + 10) = 90.
        self.assertEqual(self.choose(['a', 'big', 'c'], work, prices, 90), (['a', 'c'], ['big']))
        self.assertEqual(self.choose(['a', 'big', 'c'], work, prices, 89), (['a'], ['big', 'c']))

    def test_a_step_two_groups_share_is_counted_once(self):
        work = {'a': (['shared', 'ca'], []), 'b': (['shared', 'cb'], [])}
        prices = {'shared': 30, 'ca': 5, 'cb': 5}
        # Both: 10 + 2 * (30 + 5 + 5) = 90; counted twice it would be 150.
        self.assertEqual(self.choose(['a', 'b'], work, prices, 90), (['a', 'b'], []))

    def test_tests_last_their_sum_over_the_jobs_or_the_longest(self):
        self.assertEqual(dependents.predict(set(), [10, 10, 10, 10], {}, jobs=4, margin=1), 10)
        self.assertEqual(dependents.predict(set(), [30, 1, 1], {}, jobs=4, margin=1), 30)
        self.assertEqual(dependents.predict({'c'}, [], {'c': 40}, jobs=4, margin=1.5), 15)

    def test_a_group_with_nothing_to_do_is_neither_taken_nor_passed_over(self):
        work = {'a': ([], []), 'b': (['cb'], [1])}
        self.assertEqual(self.choose(['a', 'b'], work, {'cb': 1}, 0), ([], ['b']))


class Prices(unittest.TestCase):
    # A ninja log line of `cp a.c a.o`, written by ninja 1.11.1 for this fixture.
    LOG = '# ninja log v5\n0\t2\t1798094967331439634\ta.o\t2cccbefcc1ee8fa1\n'

    def test_a_command_hashes_as_ninja_s_log_records_it(self):
        self.assertEqual(cost.murmur64a(b'cp a.c a.o'), 0x2cccbefcc1ee8fa1)
        self.assertEqual(cost.read_log(self.LOG), {0x2cccbefcc1ee8fa1: 0.002})
        # Every tail length takes ninja's switch (1 to 7 bytes past a multiple of 8).
        self.assertEqual(len({cost.murmur64a(b'x' * n) for n in range(17)}), 17)

    def test_a_cache_hit_or_an_unseen_compile_costs_the_mean_of_the_real_ones(self):
        cmds = ['cc -c a.cpp', 'cc -c b.cpp', 'cc -c hit.cpp', 'ld -o app']
        times = {cost.murmur64a(c.encode()): s for c, s in zip(cmds, (4.0, 8.0, 0.05, 1.5))}
        p = cost.Prices(times, cmds)
        self.assertEqual([p.of(c) for c in cmds], [4.0, 8.0, 6.0, 1.5])
        self.assertEqual(p.of('cc -c new.cpp'), 6.0)
        self.assertEqual(p.of('script new'), 1.5)
        self.assertEqual(p.unseen, 2)
        self.assertEqual(p.total(['cc -c a.cpp', 'ld -o app']), 5.5)

    def test_an_unseen_compile_takes_a_reference_tree_s_time_at_the_trees_ratio(self):
        cmds = ['cc -c s%d.cpp' % i for i in range(dependents_samples())]
        times = {cost.murmur64a(c.encode()): 3.0 for c in cmds}
        reference = {'s%d.cpp' % i: 1.5 for i in range(len(cmds))}
        reference['new.cpp'] = 10.0
        p = cost.Prices(times, cmds, reference)
        self.assertEqual((p.ratio, p.of('cc -c new.cpp')), (2.0, 20.0))
        # With a sample fewer, the ratio is not believed: the tree's own mean.
        p = cost.Prices(times, cmds[1:], reference)
        self.assertEqual((p.ratio, p.of('cc -c new.cpp')), (None, 3.0))

    def test_ctest_s_record_is_read_up_to_its_failed_tests(self):
        costs = cost.read_test_costs('a_test 3 1.5\nb_test 1 4\n---\nb_test\n')
        self.assertEqual(costs, {'a_test': 1.5, 'b_test': 4.0})
        self.assertEqual(cost.test_seconds(['a_test', 'new'], costs), [1.5, 2.75])
        self.assertEqual(cost.wall(80, [1, 1, 30], jobs=8), (10, 30))


def dependents_samples():
    return cost.RATIO_SAMPLES


def listing(root, tests):
    """ctest JSON of TESTS: (name, directory defining it, its target)."""
    files = sorted({d for _, d, _ in tests})
    return {'backtraceGraph': {
        'files': [os.path.join(root, d, 'CMakeLists.txt') for d in files],
        'nodes': [{'file': i} for i in range(len(files))]},
        'tests': [{'name': n, 'backtrace': files.index(d), 'command': [],
                   'properties': [{'name': 'LABELS', 'value': ['build-target:' + t]}]}
                  for n, d, t in tests]}


class Stage(unittest.TestCase):
    """stage_dependents as the outer tier's one stage, on one job (run.JOBS = 1): a
    prediction is 1.5 * (build + tests) + 15, and the round's work ends 10 s early."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.realpath(tmp.name)
        gcc = os.path.join(self.root, 'build', 'linux-gcc')
        os.makedirs(gcc)
        Path(gcc, 'build.ninja').write_text('')
        Path(gcc, 'vtr-manifest.json').write_text(json.dumps(
            [dict(c, dir=os.path.join(self.root, c['dir'])) for c in MANIFEST]))
        self.listing = listing(self.root, [
            ('core_test', 'libraries/core/core', 'core_test'),
            ('tcp_test', 'libraries/net/tcp/tests', 'tcp_test'),
            ('http_test', 'libraries/net/http', 'http_test'),
            ('web_sim', 'examples/web/sim', 'web'),
            ('other_test', 'examples/other', 'other')])
        self.dirty = {'tcp_test': ['c tcp'], 'http_test': ['c http'], 'web': ['c web'],
                      'other': ['c other']}
        self.prices = {'c tcp': 40, 'c http': 182, 'c web': 20, 'c other': 1}
        self.uses = {'web': ['g++ -I%s/libraries/net/tcp/include -c w.cpp' % self.root],
                     'other': ['g++ -I%s/examples/other/include -c o.cpp' % self.root]}
        self.changed = ['libraries/core/core/include/vtr/core/failure.hpp']
        self.rounds, self.bases, self.state = [], 0, 'ok'
        stack = contextlib.ExitStack()
        self.addCleanup(stack.close)
        for name, value in (
                ('ROOT', self.root), ('STATE', self.root + '/state'),
                ('LOGS', self.root + '/logs'), ('JOBS', 1),
                ('TIERS', {'outer': (['linux-gcc-dependents'], 1200)}),
                ('tidy_base', lambda ledger, key, what: ('abc', 'the fixture')),
                ('changed_since', lambda base: self.changed),
                ('record_tidy_base', self.recorded),
                ('listing', lambda bdir, select: self.listing),
                ('test_units', lambda p, s, only=None: [(n, 'fp') for n in sorted(only or ())]),
                ('stage_preset', self.preset)):
            stack.enter_context(patch.object(run, name, value))
        for name, value in (('ninja_commands', self.ninja),
                            ('tree_prices', lambda bdir: types_of(self.prices)),
                            ('test_costs', lambda bdir: {'tcp_test': 10, 'http_test': 5,
                                                         'web_sim': 5, 'other_test': 1})):
            stack.enter_context(patch.object(cost, name, value))
        stack.enter_context(patch.object(run.held, 'stop_if_held', lambda root: None))
        self.addCleanup(setattr, run, 'RUN', run.RUN)
        self.passed('core_test')

    def passed(self, *names):
        run.RUN = 'fixture-run'
        ledger = run.Ledger('test-linux-gcc')
        for n in names:
            ledger.record(n, 'fp')
        ledger.save()
        runs = run.load_runs()
        runs.setdefault('completed', []).append('fixture-run')
        os.makedirs(os.path.dirname(run.runs_path()), exist_ok=True)
        Path(run.runs_path()).write_text(json.dumps(runs))

    def ninja(self, bdir, targets, cold=False):
        return [c for t in targets for c in (self.uses if cold else self.dirty).get(t, [])]

    def recorded(self, ledger, key):
        self.assertEqual(key, run.DEPENDENTS_BASES)
        self.bases += 1

    def preset(self, preset, select, dl, dry, only=None):
        self.rounds.append((sorted(only), round(dl.left())))
        if self.state == 'ok':
            self.passed(*only)
            for n in only:
                self.dirty.pop(next(t for t in self.listing['tests'] if t['name'] == n)
                               ['properties'][0]['value'][0][len('build-target:'):], None)
        return run.Result(self.state, 'ran')

    def outer(self, budget):
        out = io.StringIO()
        with patch.object(sys, 'argv', ['run.py', 'outer', '--budget', str(budget)]), \
                contextlib.redirect_stdout(out):
            status = run.main()
        self.out = out.getvalue()
        return status, self.out.splitlines()[-1]

    def test_the_dependents_that_fit_run_and_the_rest_are_named_for_the_last_line(self):
        # tcp: 15 + 1.5 * 50 = 90; with http: 15 + 1.5 * (222 + 15), over 290; with web:
        # 127.5. Then http alone: 15 + 1.5 * 187 = 295.5: inside the 300 s left, but not
        # with the round's work ending 10 s before the deadline.
        status, last = self.outer(300)
        self.assertEqual(status, 0)
        self.assertEqual([r[0] for r in self.rounds], [['tcp_test', 'web_sim']])
        self.assertLessEqual(self.rounds[0][1], 290)  # its work ends 10 s early
        self.assertGreater(self.rounds[0][1], 280)
        self.assertIn('2 of 3 dependents tested in 1 rounds (128 s predicted, 0 s taken)',
                      self.out)
        self.assertIn('every stage has passed at this tree; not reached in the budget, for '
                      'the last line: 1 dependents (libraries/net/http)', last)
        # Its sample is as long as http's 295.5 s and the 10 s stop: 6 minutes.
        self.assertIn('a sample reaches them: tools/ci.sh sample 6m --preset linux-gcc', last)
        # The base advances: http is the last line's, not the next outer run's backlog.
        self.assertEqual(self.bases, 1)

    def test_a_second_round_takes_what_fits_once_the_first_has_built(self):
        # With tcp: 15 + 1.5 * (190 + 15) = 322.5, over; alone, once tcp and web have
        # built and passed: 15 + 1.5 * 155 = 247.5.
        self.prices['c http'] = 150
        status, last = self.outer(300)
        self.assertEqual([r[0] for r in self.rounds], [['tcp_test', 'web_sim'], ['http_test']])
        self.assertEqual((status, self.bases), (0, 1))
        self.assertNotIn('not reached', last)

    def test_a_dependent_built_and_passed_is_reached_without_a_round(self):
        self.passed('tcp_test', 'http_test', 'web_sim')
        self.dirty = {}
        status, last = self.outer(300)
        self.assertEqual((status, self.rounds, self.bases), (0, [], 1))
        self.assertIn('3 of 3 dependents tested in 0 rounds', self.out)
        self.assertNotIn('not reached', last)

    def test_a_dependent_that_passed_before_its_build_changed_runs_again(self):
        self.passed('tcp_test', 'http_test', 'web_sim')
        self.dirty = {'tcp_test': ['c tcp']}
        self.outer(300)
        self.assertEqual([r[0] for r in self.rounds], [['tcp_test']])

    def test_an_application_that_uses_no_changed_component_is_not_a_dependent(self):
        self.outer(1200)
        self.assertNotIn('other_test', [n for r in self.rounds for n in r[0]])

    def test_a_dependent_that_fails_fails_the_tier(self):
        self.state = 'FAIL'
        status, last = self.outer(300)
        self.assertEqual(status, 1)
        self.assertIn('1 stages failed: linux-gcc-dependents', last)
        self.assertEqual(self.bases, 0)  # a failure is tested again at the next run
        self.assertIn('not reached in the budget, for the last line: 1 dependents', last)
        self.assertIn('tools/ci.sh sample 20m --preset', last)  # not priced: the longest

    def test_a_round_stopped_short_of_the_deadline_is_not_reached_not_over_budget(self):
        self.state = 'left'
        status, last = self.outer(300)
        self.assertEqual((status, self.bases), (0, 1))
        self.assertIn('every stage has passed at this tree; not reached in the budget, for '
                      'the last line: 3 dependents (libraries/net/tcp, examples/web, '
                      'libraries/net/http)', last)
        # All three: 15 + 1.5 * (242 + 20) = 408 s, and the stop: 7 minutes.
        self.assertIn('tools/ci.sh sample 7m --preset', last)

    def test_a_sample_s_length_is_whole_minutes_up_to_twenty(self):
        self.assertEqual([run.sample_minutes(s) for s in (0, 50, 50.5, 295.5, 1190, 1191,
                                                          5000, None)],
                         [1, 1, 2, 6, 20, 20, 20, 20])

    def test_nothing_starts_before_the_changed_components_own_tests_passed(self):
        # And the tier fails: it tested nothing of the change.
        Path(run.Ledger('test-linux-gcc').path).unlink()
        status, last = self.outer(1200)
        self.assertEqual((status, self.rounds, self.bases), (1, [], 0))
        self.assertIn('1 stages failed: linux-gcc-dependents', last)
        self.assertIn("not started: the changed components' own tests have not all passed "
                      'at this tree (1: core_test)', self.out)
        self.assertIn('3 dependents (libraries/net/tcp, libraries/net/http, examples/web)', last)

    def test_a_tree_wide_change_deferred_by_linux_gcc_changed_is_tested_here(self):
        # The sequence on main after a merge: linux-gcc-changed's base is its last
        # completed run's, and from there a tree-wide file changed, so it defers every
        # test to this stage; this stage has no base of its own yet and falls back to
        # HEAD's first parent, from which only tcp changed, whose own tests linux-gcc-changed
        # never ran. It takes linux-gcc-changed's change too, so it starts, nearest first.
        since = {'old': ['cmake/vtr.cmake', 'libraries/net/tcp/src/a.cpp'],
                 'parent': ['libraries/net/tcp/src/a.cpp']}
        stages = run.Ledger('stages')
        stages.data[run.CHANGED_BASES] = [{'commit': 'old', 'run': 'fixture-run'}]
        stages.save()
        heads = {('rev-parse', 'HEAD'): 'head', ('merge-base', 'HEAD', 'main'): 'head',
                 ('rev-parse', 'HEAD^1'): 'parent'}
        recorded = []
        with patch.object(run, 'TIERS', {'outer': (
                ['linux-gcc-changed', 'linux-gcc-dependents'], 1200)}), \
                patch.object(run, 'tidy_base', REAL_TIDY_BASE), \
                patch.object(run, 'record_tidy_base',
                             lambda ledger, key, tested_from=None: recorded.append(
                                 (key, tested_from)) or REAL_RECORD(ledger, key, tested_from)), \
                patch.object(run, 'git_out', lambda *a: heads.get(a, 'ok')), \
                patch.object(run, 'changed_since', lambda base: since[base]):
            status, last = self.outer(1200)
        self.assertEqual(status, 0)
        self.assertIn('a tree-wide file: every component is a dependent', self.out)
        self.assertIn("with linux-gcc-changed's since old", self.out)
        self.assertEqual([r[0] for r in self.rounds],
                         [['http_test', 'other_test', 'tcp_test', 'web_sim']])
        self.assertEqual(recorded, [(run.CHANGED_BASES, 'old'), (run.DEPENDENTS_BASES, None)])

    def test_the_change_taken_from_linux_gcc_changed_is_its_newest_counting_run_s(self):
        since = {'abc': ['libraries/net/tcp/src/a.cpp'], 'old': ['cmake/vtr.cmake']}
        stages = run.Ledger('stages')
        stages.data[run.CHANGED_BASES] = [
            {'commit': 'x', 'run': 'fixture-run', 'from': 'old'},
            {'commit': 'y', 'run': 'an-unfinished-run', 'from': 'gone'}]  # does not count
        stages.save()
        with patch.object(run, 'changed_since', lambda base: since[base]):
            ch = run.Change(run.Deadline(60), False, run.DEPENDENTS_BASES, 'dependents',
                            also=run.CHANGED_BASES)
        self.assertIsNone(ch.early)
        self.assertEqual(ch.changed, ['cmake/vtr.cmake', 'libraries/net/tcp/src/a.cpp'])
        self.assertIsNone(ch.dirs)  # tree-wide
        since['old'] = None  # git cannot diff against it: a failure, not a smaller change
        with patch.object(run, 'changed_since', lambda base: since[base]):
            ch = run.Change(run.Deadline(60), False, run.DEPENDENTS_BASES, 'dependents',
                            also=run.CHANGED_BASES)
        self.assertEqual((ch.early.state, ch.early.note),
                         ('FAIL', 'git cannot diff against old (changed-bases)'))

    def test_a_tree_wide_change_some_of_whose_tests_ran_passes_naming_the_rest(self):
        self.changed = ['cmake/vtr.cmake']
        status, last = self.outer(300)  # http (182 s to build) does not fit with the rest
        self.assertEqual(status, 0)
        self.assertTrue(self.rounds)
        self.assertIn('not reached in the budget, for the last line: 1 dependents '
                      '(libraries/net/http)', last)

    def test_a_tree_wide_change_none_of_whose_tests_ran_fails(self):
        self.changed = ['cmake/vtr.cmake']
        self.prices.update({'c other': 100, 'c web': 100})  # nothing fits 60 s
        status, last = self.outer(60)
        self.assertEqual((status, self.rounds, self.bases), (1, [], 0))
        self.assertIn('a tree-wide change, and no dependent fit what the budget left: none '
                      'of its tests ran', self.out)

    def test_a_tree_wide_change_takes_every_component_nearest_the_root_first(self):
        self.changed = ['cmake/vtr.cmake']
        self.dirty['core_test'] = ['c core']
        self.prices['c core'] = 1
        self.outer(1200)
        self.assertEqual([r[0] for r in self.rounds],
                         [['core_test', 'http_test', 'other_test', 'tcp_test', 'web_sim']])

    def test_documents_alone_have_no_dependents(self):
        self.changed = ['plan/tools.md']
        status, _ = self.outer(1200)
        self.assertEqual((status, self.rounds, self.bases), (0, [], 1))


class Share(unittest.TestCase):
    """The last line's cut: linux-asan's scope in its share of what is left, nearest the
    dependency root first, run under main() as a two-stage last line (linux-asan, then a
    stand-in tidy: shares 300 and 200, so linux-asan's is 60 % of what is left), on one
    job: a prediction is 1.5 * (build + tests) + 15."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = os.path.realpath(tmp.name)
        asan = os.path.join(self.root, 'build', 'linux-asan')
        os.makedirs(asan)
        Path(asan, 'build.ninja').write_text('')
        Path(asan, 'vtr-manifest.json').write_text(json.dumps(
            [dict(c, dir=os.path.join(self.root, c['dir'])) for c in MANIFEST]))
        self.listing = listing(self.root, [
            ('http_test', 'libraries/net/http', 'http_test'),
            ('core_test', 'libraries/core/core', 'core_test'),
            ('dns_test', 'libraries/net/dns', 'dns_test'),
            ('tcp_test', 'libraries/net/tcp/tests', 'tcp_test'),
            ('web_example', 'examples/web', 'web')])  # not in linux-asan's scope
        self.dirty = {t: ['c ' + t] for t in ('core_test', 'tcp_test', 'http_test',
                                              'dns_test', 'web')}
        self.prices = {'c core_test': 40, 'c tcp_test': 100, 'c http_test': 500,
                       'c dns_test': 20, 'c web': 1}
        self.rounds, self.tidy, self.state, self.cmds = [], [], 'ok', []
        stages = dict(run.STAGES, tidy=self.tidied)
        stack = contextlib.ExitStack()
        self.addCleanup(stack.close)
        for name, value in (
                ('ROOT', self.root), ('STATE', self.root + '/state'),
                ('LOGS', self.root + '/logs'), ('JOBS', 1), ('STAGES', stages),
                ('TIERS', {'last-line': (['linux-asan', 'tidy'], 3600)}),
                ('run_cmd', lambda cmd, *a, **k: self.cmds.append(cmd) or (0, False)),
                ('listing', lambda bdir, select: self.listing),
                # A test's fingerprint changes when its binary is built.
                ('test_units', lambda p, s, only=None: [
                    (n, 'fp' if n in self.dirty else 'built') for n in sorted(only or ())]),
                ('stage_preset', self.preset)):
            stack.enter_context(patch.object(run, name, value))
        for name, value in (('ninja_commands',
                             lambda bdir, targets, cold=False: [
                                 c for t in targets for c in self.dirty.get(t, [])]),
                            ('tree_prices', lambda bdir, reference=None: types_of(self.prices)),
                            ('test_costs', lambda bdir: {'other': 1})):  # 1 s a test
            stack.enter_context(patch.object(cost, name, value))
        stack.enter_context(patch.object(run.held, 'stop_if_held', lambda root: None))
        self.addCleanup(setattr, run, 'RUN', run.RUN)

    def tidied(self, dl, dry):
        self.tidy.append(round(dl.left()))
        return run.Result('ok', 'tidied')

    def preset(self, preset, select, dl, dry, only=None, tag=None):
        self.assertEqual((preset, tag, dry), ('linux-asan', 'linux-asan', False))
        self.rounds.append((sorted(only), round(dl.left())))
        if self.state in ('ok', 'partial'):  # partial: the first passes, then the share ends
            run.RUN = 'fixture-run'
            ledger = run.Ledger('test-linux-asan')
            for n in sorted(only)[:1] if self.state == 'partial' else only:
                ledger.record(n, 'built')
                self.dirty.pop(n, None)
            ledger.save()
            runs = run.load_runs()
            runs.setdefault('completed', []).append('fixture-run')
            os.makedirs(os.path.dirname(run.runs_path()), exist_ok=True)
            Path(run.runs_path()).write_text(json.dumps(runs))
        return run.Result('left' if self.state == 'partial' else self.state, 'ran')

    def last_line(self, budget):
        out = io.StringIO()
        with patch.object(sys, 'argv', ['run.py', 'last-line', '--budget', str(budget)]), \
                contextlib.redirect_stdout(out):
            status = run.main()
        self.out = out.getvalue()
        return status, self.out.splitlines()[-1]

    def test_the_groups_nearest_the_root_that_fit_the_share_run_and_the_rest_are_named(self):
        # A 600 s share: core 76.5; with tcp 228; with http 15 + 1.5 * 643, over; with dns
        # 259.5. Then http alone: 15 + 1.5 * 501 = 766.5, over the 590 s left.
        status, last = self.last_line(1000)
        self.assertEqual(status, 0)
        self.assertEqual([r[0] for r in self.rounds], [['core_test', 'dns_test', 'tcp_test']])
        self.assertLessEqual(self.rounds[0][1], 590)  # the share, less the round's stop
        self.assertGreater(self.rounds[0][1], 580)
        self.assertEqual(self.cmds, [['cmake', '--preset', 'linux-asan']])
        self.assertIn('3 of 4 groups tested in 1 rounds in a 600 s share', self.out)
        self.assertIn('every stage has passed at this tree; not reached in their shares: '
                      'linux-asan 1 (libraries/net/http)', last)
        # What the preset did not use is the next stage's: the tidy has the rest.
        self.assertGreater(self.tidy[0], 990)

    def test_a_second_round_takes_what_fits_once_the_first_has_built(self):
        self.prices['c http_test'] = 300  # alone: 15 + 1.5 * 301 = 466.5
        status, last = self.last_line(1000)
        self.assertEqual([r[0] for r in self.rounds],
                         [['core_test', 'dns_test', 'tcp_test'], ['http_test']])
        self.assertEqual(status, 0)
        self.assertNotIn('not reached', last)

    def test_the_share_is_the_preset_s_weight_over_the_stages_ahead(self):
        dl = run.Deadline(1000)
        with patch.object(run, 'AHEAD', ['linux-gcc', 'linux-asan', 'tidy', 'fuzz']):
            self.assertAlmostEqual(run.share('linux-asan', dl), 1000 * 300 / 560, delta=1)
        with patch.object(run, 'AHEAD', ['tidy']):  # a stage is always among its own
            self.assertAlmostEqual(run.share('linux-asan', dl), 600, delta=1)
        self.assertEqual(set(run.LAST_SHARES), set(run.LAST_LINE[run.LAST_LINE.index(
            'linux-gcc') + 1:]) - {'linux-gcc'})

    def test_when_nothing_fits_its_share_the_cheapest_group_runs_in_the_tier_s_time(self):
        # A 60 s share (50 s after the stop): nothing fits; dns, the cheapest (61.5 s),
        # fits the 90 s the tier has after its stop. Only once: then core (76.5 s) would
        # fit the tier's time too, but not the share.
        self.prices['c dns_test'] = 30
        status, last = self.last_line(100)
        self.assertEqual(status, 0)
        self.assertEqual([r[0] for r in self.rounds], [['dns_test']])
        self.assertGreater(self.rounds[0][1], 80)  # the tier's time, not the share's
        self.assertIn('linux-asan 3 (libraries/core/core, libraries/net/tcp, '
                      'libraries/net/http)', last)

    def test_when_not_even_the_cheapest_fits_the_tier_nothing_runs_and_all_are_named(self):
        self.prices['c dns_test'] = 40  # 76.5 s, over the 60 s the tier has after its stop
        status, last = self.last_line(70)
        self.assertEqual((status, self.rounds), (0, []))
        self.assertIn('linux-asan 4 (libraries/core/core, libraries/net/tcp, '
                      'libraries/net/http, libraries/net/dns)', last)

    def test_a_failed_round_fails_the_tier_and_names_what_it_did_not_reach(self):
        self.state = 'FAIL'
        status, last = self.last_line(1000)
        self.assertEqual(status, 1)
        self.assertIn('1 stages failed: linux-asan', last)
        self.assertIn('linux-asan 1 (libraries/net/http)', last)

    def label_tcp_contract(self):
        listing = json.loads(json.dumps(self.listing))
        for t in listing['tests']:
            if t['name'] == 'tcp_test':
                t['properties'][0]['value'].append('compiler-contract:/probe.cpp')
        self.listing = listing

    def test_other_presets_do_not_take_a_contract_round(self):
        # tidy reads linux-clang's ledger alone (tidy_contracts.ast_sources): linux-asan
        # keeps the predicted rounds.
        self.label_tcp_contract()
        status, last = self.last_line(1000)
        self.assertEqual(status, 0)
        self.assertEqual([r[0] for r in self.rounds], [['core_test', 'dns_test', 'tcp_test']])
        self.assertIn('3 of 4 groups tested in 1 rounds in a 600 s share', self.out)

    def test_linux_clang_runs_its_compiler_contract_tests_first_in_a_round_of_their_own(self):
        # tidy needs every compiler-contract test passed on linux-clang's ledger: those
        # tests run before the rest, alone, even when all would fit at once, and a group
        # whose other tests did not run comes back for them.
        # tcp_test compiles a source outside the compile database; core_test's labelled
        # source is in it, so only tcp_test is tidy's prerequisite.
        source = os.path.join(self.root, 'libraries/net/tcp/tests/tcp_test.cpp')
        compiled = os.path.join(self.root, 'libraries/media/theme/tests/theme_refused.cpp')
        for t in self.listing['tests']:
            if t['name'] == 'tcp_test':
                t['command'] = ['/usr/bin/clang++-20', '-c', source]
                t['properties'][0]['value'].append('compiler-contract:' + source)
            elif t['name'] == 'core_test':
                t['command'] = ['/usr/bin/clang++-20', '-c', compiled]
                t['properties'][0]['value'].append('compiler-contract:' + compiled)
        self.listing['tests'].append(
            {'name': 'tcp_more_test', 'backtrace': self.listing['tests'][3]['backtrace'],
             'command': [], 'properties': [{'name': 'LABELS', 'value': ['build-target:tcp_more']}]})
        clang = os.path.join(self.root, 'build', 'linux-clang')
        os.makedirs(clang, exist_ok=True)
        Path(clang, 'build.ninja').write_text('')
        Path(clang, 'compile_commands.json').write_text(json.dumps(
            [{'directory': self.root, 'file': compiled, 'command': 'clang++ -c'}]))
        Path(clang, 'vtr-manifest.json').write_text(
            Path(self.root, 'build', 'linux-asan', 'vtr-manifest.json').read_text())
        preset = self.preset

        def clang_preset(name, select, dl, dry, only=None, tag=None):
            self.assertEqual((dry, tag), (False, name))
            self.assertIn(name, ('linux-asan', 'linux-clang'))
            if name != 'linux-clang':
                return preset(name, select, dl, dry, only, tag)
            ledger = run.Ledger('test-linux-clang')
            fps = dict(run.test_units('linux-clang', [], only))
            pending = [n for n in sorted(only) if not ledger.done(n, fps[n])]
            self.rounds.append((pending, round(dl.left())))
            run.RUN = 'fixture-run'
            for n in pending:
                self.dirty.pop(n, None)
                ledger.record(n, 'built')
            ledger.save()
            runs = run.load_runs()
            runs.setdefault('completed', []).append('fixture-run')
            os.makedirs(os.path.dirname(run.runs_path()), exist_ok=True)
            Path(run.runs_path()).write_text(json.dumps(runs))
            return run.Result('ok', 'ran')

        with patch.multiple(run, TIERS={'last-line': (['linux-clang', 'tidy'], 3600)},
                            stage_preset=clang_preset,
                            tidy_sources=lambda: ['libraries/net/tcp/tests/tcp_test.cpp',
                                                  'libraries/media/theme/tests/theme_refused.cpp'],
                            tidy_groups=lambda srcs: {'linux-clang': list(srcs)}):
            status, last = self.last_line(1000)
        self.assertEqual(status, 0)
        self.assertEqual([r[0] for r in self.rounds],
                         [['tcp_test'], ['core_test', 'dns_test', 'tcp_more_test']])
        self.assertIn('3 of 4 groups tested in 2 rounds in a 500 s share', self.out)
        self.assertIn('not reached in their shares: linux-clang 1 (libraries/net/http)', last)

    def test_a_round_stopped_at_its_share_is_not_reached_not_over_budget(self):
        self.state = 'left'
        status, last = self.last_line(1000)
        self.assertEqual(status, 0)
        self.assertIn('every stage has passed at this tree; not reached in their shares: '
                      'linux-asan 4 (libraries/core/core, libraries/net/tcp, '
                      'libraries/net/dns, libraries/net/http)', last)

    def test_of_a_round_stopped_at_its_share_the_groups_that_passed_are_reached(self):
        self.state = 'partial'  # core passes, at its rebuilt binary's fingerprint
        status, last = self.last_line(1000)
        self.assertEqual(status, 0)
        self.assertIn('1 of 4 groups tested in 1 rounds', self.out)
        self.assertIn('not reached in their shares: linux-asan 3 (libraries/net/tcp, '
                      'libraries/net/dns, libraries/net/http)', last)

    def test_groups_built_and_passed_are_reached_without_a_round(self):
        self.last_line(1000)
        self.rounds, self.prices['c http_test'] = [], 300
        status, last = self.last_line(1000)
        self.assertEqual([r[0] for r in self.rounds], [['http_test']])
        self.assertIn('4 of 4 groups tested in 1 rounds', self.out)

    def test_a_tree_without_its_manifest_fails_the_stage(self):
        Path(self.root, 'build', 'linux-asan', 'vtr-manifest.json').unlink()
        status, last = self.last_line(1000)
        self.assertEqual((status, self.rounds), (1, []))
        self.assertIn('no vtr-manifest.json in', self.out)

    def test_the_verdict_lists_each_preset_s_groups_apart_from_outer_s_dependents(self):
        said = run.verdict([], [], unreached=['libraries/net/tcp', 'linux-asan:hal/virtio',
                                               'kvm-x86_64:platforms/pc',
                                               'linux-asan:libraries/net/ip'])
        self.assertEqual(said, 'every stage has passed at this tree; not reached in the '
                         'budget, for the last line: 1 dependents (libraries/net/tcp); a '
                         'sample reaches them: tools/ci.sh sample 20m --preset linux-gcc '
                         '--tests-only --unreached; not '
                         'reached in their shares: linux-asan 2 (hal/virtio, '
                         'libraries/net/ip); kvm-x86_64 1 (platforms/pc)')


def types_of(prices):
    """A stand-in for cost.Prices over a {command: seconds} table."""
    class Table:
        def of(self, command):
            return prices[command]

        def real_compiles(self, commands):
            return {}
    return Table()


if __name__ == '__main__':
    unittest.main()
