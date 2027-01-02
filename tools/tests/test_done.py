"""tools/done.py: the order of the tests, what fits, the ten minutes of a feature across worktrees
and branches, the stop, and that nothing which was not reached is called passed. Stand-ins give the
tests and their times; git and the commands that run are real, in a directory of the test's own.
Mutations: done_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import types
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import done  # noqa: E402
from ci.history import history, store  # noqa: E402

LIB = 'libraries/net/dns'


def item(name, median=1.0, definer=LIB + '/tests', failed=False, passed=False, current='F',
         preset='linux-gcc'):
    it = history.Item('%s %s' % (preset, name), 'ctest', preset, name, definer=definer)
    it.current = current
    it.facts = types.SimpleNamespace(failed_last=failed, median=median, here=passed)
    return it


class Order(unittest.TestCase):
    code = {LIB + '/src/a.cpp', LIB + '/tests/x_test.cpp', 'tools/check.py'}

    def step(self, it, *inputs, kills=()):
        return done.step(it, set(inputs), self.code, [LIB], dict.fromkeys(kills, 1))

    def test_each_step(self):
        source = LIB + '/src/a.cpp'
        self.assertEqual(self.step(item('a_test', failed=True), source), 'failed')
        self.assertEqual(self.step(item('dns_frames'), source), 'sizes')
        self.assertEqual(self.step(item('x_test'), source, LIB + '/tests/x_test.cpp'), 'own')
        self.assertEqual(self.step(item('k_test'), source, kills=['k_test']), 'killers')
        self.assertEqual(self.step(item('b_test'), source), 'component')
        self.assertEqual(self.step(item('u_test', definer='examples/web'), source), 'users')

    def test_only_the_test_whose_source_changed_is_a_changed_one(self):
        both = LIB + '/src/a.cpp', LIB + '/tests/x_test.cpp'  # each reads all of tests/
        self.assertEqual(self.step(item('b_test'), *both), 'component')
        part = item('x_part_2')
        part.targets = ['build/bin/x_test']
        self.assertEqual(self.step(part, *both), 'own')

    def test_a_budget_of_a_user_is_a_users_test(self):
        self.assertEqual(self.step(item('web_frames', definer='examples/web'),
                                   LIB + '/src/a.cpp'), 'users')

    def test_a_directory_whose_name_begins_the_same_is_another(self):
        self.assertEqual(self.step(item('y', definer=LIB + '-more/tests'), LIB + '/src/a.cpp'),
                         'users')

    def test_quick_ones_first_in_a_step(self):
        its = [item('slow', 9), item('quick', 1), item('unknown', None), item('first', 50)]
        steps = {it.key: 'component' for it in its}
        steps['linux-gcc first'] = 'failed'
        self.assertEqual([it.name for it in done.order(its, steps)],
                         ['first', 'quick', 'unknown', 'slow'])

    def test_who_kills_in_a_changed_file(self):
        found = done.killers([{'file': LIB + '/src/a.cpp', 'test': 'a,b'}, {
            'file': 'other.cpp', 'test': 'c'}, {'file': 'tools/check.py', 'cmd': 'x'}], self.code)
        self.assertEqual(sorted(found), ['a', 'b'])


class Pick(unittest.TestCase):
    def pick(self, its, work, seconds, step='component'):
        taken, over = done.pick(its, {it.key: step for it in its}, work, seconds, 1)
        return [it.name for it in taken], [it.name for it in over]

    def test_a_shared_build_counts_once(self):
        its = [item('a'), item('b'), item('c')]
        work = {its[0].key: ({'lib': 40}, [1]), its[1].key: ({'lib': 40}, [1]),
                its[2].key: ({'own': 40}, [1])}
        # 15 s for the round, and all others times 1.5: 63 + 1.5 with a and b, 126 with c.
        self.assertEqual(self.pick(its, work, 125), (['a', 'b'], ['c']))

    def test_one_that_takes_most_of_the_time_is_left(self):
        its = [item('long'), item('b')]
        work = {its[0].key: ({}, [50]), its[1].key: ({}, [1])}
        self.assertEqual(self.pick(its, work, 140), (['b'], ['long']))

    def test_one_without_a_price_is_left(self):
        its = [item('a')]
        self.assertEqual(self.pick(its, {}, 100), ([], ['a']))


class FakeHistory:
    """history.History over `tests`, [(Item, what it reads)]."""

    def __init__(self, tests):
        self.tests, self.preset, self.priced = tests, 'linux-gcc', []
        # The last results at the inputs of now: `passed` of an item is True, or an outcome.
        self.db = {(it.key, it.current): 'passed' if it.facts.here is True else it.facts.here
                   for it, _ in tests if it.facts.here}
        reads = {it.name: (set(files), '', False) for it, files in tests}
        self.state = types.SimpleNamespace(of=lambda p: types.SimpleNamespace(
            inputs=reads.get, info={n: (['prog-' + n], {}, None) for n in reads},
            target_inputs={'shop': (frozenset({LIB + '/src/a.cpp', done.SERVERS + 'vtr/x.hpp'}),
                                    (), False)}.get))

    def load(self, _kinds):
        return [it for it, _ in self.tests]

    def work(self, items):
        self.priced += [it.name for it in items]
        return {it.key: ({}, [1.0]) for it in items}

    def current(self, items):
        pass

    facts = current


class Chosen(unittest.TestCase):
    """The Choice for a changed src/a.cpp."""

    def choice(self, tests, rows=(), files=(LIB + '/src/a.cpp',), presets=None, unjudged=()):
        fakes = {'linux-gcc': FakeHistory(tests), **{
            p: FakeHistory(t) for p, t in (presets or {}).items()}}
        for p, h in fakes.items():
            h.preset = p
        with patch.object(done.merge_state, 'base_of', lambda root: 'B'), \
                patch.object(done, 'at_inputs', lambda db: db), \
                patch.object(done.merge_state, 'changed', lambda root, base: list(files)), \
                patch.object(done.specs, 'tracked_specs', lambda root: []), \
                patch.object(done.gate, 'component_of', lambda f, root: (
                    'dns', LIB) if f.startswith(LIB) else None), \
                patch.object(done.check, 'configured_here', lambda p: p in fakes), \
                patch.object(done.Choice, 'unjudged', staticmethod(lambda r, b: list(unjudged))):
            return done.Choice('/x', None, 300, list(rows),
                               lambda root, db, preset, state: fakes[preset])

    def test_only_what_reads_the_change_and_has_not_passed(self):
        source = LIB + '/src/a.cpp'
        c = self.choice([(item('due'), [source]), (item('done', passed=True), [source]),
                         (item('far'), ['other.cpp'])])
        self.assertEqual([it.name for it in c.picks], ['due'])
        self.assertEqual((c.passed, c.over, c.unread), (1, [], set()))

    def test_the_last_result_of_another_checkout_says_nothing_of_these_inputs(self):
        source = [LIB + '/src/a.cpp']
        c = self.choice([(item('red_there', failed=True, passed=True), source),
                         (item('red_here', passed='failed'), source)])
        self.assertEqual((c.passed, [it.name for it in c.picks]), (1, ['red_here']))
        self.assertEqual(c.steps['linux-gcc red_here'], 'failed')

    def test_what_a_run_left_out_waits_until_its_inputs_change(self):
        tests = [(item('same', current='F'), [LIB + '/src/a.cpp']),
                 (item('changed', current='G'), [LIB + '/src/a.cpp'])]
        c = self.choice(tests, [{'left': {'linux-gcc same': 'F', 'linux-gcc changed': 'F'}}])
        self.assertEqual([it.name for it in c.picks], ['changed'])
        self.assertEqual(c.kept, 1)

    def test_a_test_that_failed_is_never_left_out(self):
        tests = [(item('broken', failed=True), [LIB + '/src/a.cpp']),
                 (item('other'), [LIB + '/src/a.cpp'])]
        c = self.choice(tests, [{'left': {'linux-gcc broken': 'F'}}])
        self.assertEqual(c.kept, 0)
        c.fit(1)
        self.assertEqual([it.name for it in c.picks], ['broken'])
        self.assertEqual(c.left, {'linux-gcc other': 'F'})
        c.fit(300)
        self.assertEqual(([it.name for it in c.picks], c.left), (['broken', 'other'], {}))

    def test_more_failed_tests_than_are_priced_are_all_picked(self):
        source = [LIB + '/src/a.cpp']
        with patch.object(done, 'PRICED', 1):
            c = self.choice([(item('a', failed=True), source), (item('b', failed=True), source),
                             (item('c'), source)])
        self.assertEqual([it.name for it in c.picks], ['a', 'b'])
        self.assertEqual(c.left, {'linux-gcc c': 'F'})

    def test_what_is_left_is_noted_with_its_inputs(self):
        with patch.object(done, 'PRICED', 1):
            c = self.choice([(item('a'), [LIB + '/src/a.cpp']), (item('b'), [LIB + '/src/a.cpp'])])
        self.assertEqual(c.left, {'linux-gcc b': 'F'})

    def test_another_preset_only_for_what_no_test_here_reads(self):
        windows = [(item('win_test', preset='windows-clang'), [LIB + '/src/win.cpp']),
                   (item('win_same', preset='windows-clang'), [LIB + '/src/a.cpp']),
                   (item('win_user', definer='examples/web', preset='windows-clang'),
                    [LIB + '/src/win.cpp'])]
        here = [(item('a'), [LIB + '/src/a.cpp'])]
        c = self.choice(here, files=[LIB + '/src/a.cpp', LIB + '/src/win.cpp', LIB + '/src/n.cpp'],
                        presets={'windows-clang': windows})
        self.assertEqual([it.name for it in c.picks], ['a', 'win_test'])
        self.assertEqual(c.unread, {LIB + '/src/n.cpp'})
        c = self.choice(here, presets={'windows-clang': windows})
        self.assertEqual([it.name for it in c.picks], ['a'])

    def test_new_seeds_for_the_tests_that_search(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, LIB, 'tests'))
            names = [LIB + '/tests/%s_test.cpp' % n for n in 'ab']
            for f, text in zip(names, ('sim::search(9, run);', 'int x;')):
                Path(d, f).write_text(text)
            reads = [LIB + '/src/a.cpp', *names]
            c = self.choice([(item('a_test'), reads), (item('b_test'), reads)])
            self.assertEqual(c.searches(d), [('a_test', ['prog-a_test'])])
            self.assertEqual(c.on_purpose, [])

    def test_no_new_seeds_for_what_breaks_rules_on_purpose(self):
        search = 'sim::search(9, run);\n'
        says = '// A test.\n// Breaks rules on purpose, with any seeds.\n'
        story = 'seed 2 breaks the rule "one pizza"\n    0.000 s  ordered\n'
        programs = {'says': (says + search, None),
                    'quotes': (search + 'f("// Breaks rules on purpose");\n', None),
                    'story': (search, story),
                    'good': (search, '9 runs\n no seed 2 breaks the rule'),
                    'neither': (says, story)}
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, LIB, 'examples'))
            reads = [LIB + '/src/a.cpp']
            for name, (text, output) in programs.items():
                reads.append('%s/examples/%s.cpp' % (LIB, name))
                Path(d, reads[-1]).write_text(text)
                if output:
                    Path(d, LIB, 'examples', name + '.out').write_text(output)
            c = self.choice([(item(name), reads) for name in programs])
            self.assertEqual(sorted(name for name, _ in c.searches(d)), ['good', 'quotes'])
            self.assertEqual(sorted(c.on_purpose), ['says', 'story'])

    def test_who_calls_a_changed_tool_is_counted_and_not_run(self):
        web = {'definer': 'examples/web'}
        c = self.choice([(item('footprint', **web), ['tools/a.py']),
                         (item('user', **web), ['tools/a.py', LIB + '/src/a.cpp']),
                         (item('own'), ['tools/a.py']),
                         (item('red', failed=True, **web), ['tools/a.py'])],
                        files=['tools/a.py', LIB + '/src/a.cpp'])
        self.assertEqual([it.name for it in c.picks], ['red', 'own', 'user'])
        self.assertEqual((c.callers, c.over), (1, []))

    def test_a_changed_tool_is_not_told_as_unread(self):
        self.assertEqual(self.choice([], files=['tools/a.py', 'tools/a.sh']).unread,
                         {'tools/a.sh'})

    def test_the_contract_is_named_for_what_a_server_of_the_benchmark_is_made_from(self):
        ours, each = [done.CONTRACT[0]], [done.CONTRACT[1]]
        for files, named in (
                ([LIB + '/src/a.cpp'], ours), ([LIB + '/src/other.cpp'], []),
                ([done.SERVERS + 'vtr/x.hpp'], ours), ([done.SERVERS + 'vtr/image.py'], []),
                ([done.SERVERS + 'tokio/src/main.rs'], each),
                (['benchmarks/suite/techempower.py', LIB + '/src/a.cpp'], each),
                (['benchmarks/suite/suite_page.py'], [])):
            self.assertEqual(self.choice([], files=files).contracts, named, files)

    def test_the_contract_is_asked_of_what_was_just_built(self):
        first, then = done.CONTRACT[0].split(' && ')
        self.assertEqual(first, 'tools/check.py build -p linux-gcc shop')
        # Without --built-elsewhere, by which an old program is taken.
        self.assertEqual(then, 'python3 benchmarks/suite/conformance.py '
                         'build/linux-gcc/vtr/shop/shop')
        self.assertTrue(done.CONTRACT[1].endswith(' FOLDER --only build,contract'))

    def test_a_document_or_a_spec_is_no_code(self):
        c = self.choice([(item('a'), [LIB + '/README.md'])],
                        files=[LIB + '/README.md', LIB + '/tests/mutations.json'])
        self.assertEqual((c.picks, c.names), ([], []))

    def test_the_entries_of_the_branch_take_their_time_from_the_tests(self):
        entry = ('s.json', 3, {'file': 'f', 'from': 'a', 'to': 'b', 'cmd': 'x'})
        with patch.object(done.pack, 'predicted', lambda keys, work, jobs=8: 500.0):
            c = self.choice([], unjudged=[entry])
        self.assertEqual((c.mutations, c.for_tests),
                         (done.MUTATIONS, 300 - done.MUTATIONS - done.SEEDS))
        self.assertEqual([(it.spec, it.index) for it in c.late], [('s.json', 3)])


class Allowance(unittest.TestCase):
    def row(self, seconds, branch='b'):
        return {'seconds': seconds, 'branch': branch}

    def test_a_first_run_has_ten_minutes(self):
        self.assertEqual(done.allowance([], 'b'), (600, 0, 600))

    def test_a_later_one_what_is_left(self):
        self.assertEqual(done.allowance([self.row(300), self.row(50)], 'b'), (250, 350, 600))

    def test_a_repair_has_three_minutes_at_least(self):
        self.assertEqual(done.allowance([self.row(590)], 'b'), (180, 590, 600))

    def test_the_features_of_a_merge_add_up(self):
        rows = [self.row(500, 'one'), self.row(300, 'two')]
        self.assertEqual(done.allowance(rows, 'main'), (400, 800, 1200))
        self.assertEqual(done.allowance([*rows, self.row(100, 'main')], 'main')[2], 1200)

    def test_never_more_than_ten_minutes_for_one_run(self):
        rows = [self.row(1, 'one'), self.row(1, 'two')]
        self.assertEqual(done.allowance(rows, 'main')[0], 600)


class Notes(unittest.TestCase):
    def test_the_runs_on_commits_that_are_not_on_main(self):
        with tempfile.TemporaryDirectory() as d:
            def git(*args):
                return subprocess.run(['git', '-c', 'user.name=a', '-c', 'user.email=a@b', *args],
                                      cwd=d, check=True, capture_output=True, text=True).stdout
            git('init', '-q', '-b', 'work')
            ids = []
            for n in range(3):
                git('commit', '-q', '--allow-empty', '-m', str(n))
                ids.append(git('rev-parse', 'HEAD').strip())
            git('update-ref', 'refs/remotes/origin/main', ids[0])
            git('checkout', '-q', '--detach', ids[1])
            path = os.path.join(d, 'notes')
            self.assertEqual(done.runs_of(d, path, 'b'), [])
            now = time.time() + 9
            Path(path).write_text(''.join(json.dumps(
                {'head': head, 'branch': branch, 'at': at}) + '\n' for head, branch, at in (
                    (ids[0], 'b', now), (ids[1], 'other', 1), (ids[2], 'other', now),
                    ('amended', 'b', now), ('before', 'b', 1), ('elsewhere', 'HEAD', now))))
            self.assertEqual([r['head'] for r in done.runs_of(d, path, 'b')],
                             [ids[1], 'amended'])
            self.assertEqual([r['head'] for r in done.runs_of(d, path, 'HEAD')], [ids[1]])


class Running(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = folder.name
        os.mkdir(os.path.join(self.root, 'tools'))
        here = patch.object(history, 'ROOT', self.root)  # where its commands run
        here.start()
        self.addCleanup(here.stop)

    def run_(self, seconds=60):
        return done.Run(self.root, time.monotonic() + done.STOP + seconds)

    def script(self, r, text, seconds=30):
        Path(self.root, 'tools', 's.py').write_text(text)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            r.script('part', ['s.py'], seconds)
        return said.getvalue()

    def test_passed_failed_and_stopped(self):
        r = self.run_()
        self.assertIn('done: part: passed', self.script(r, 'print("fine")'))
        self.assertEqual((r.failed, r.unreached), ([], []))
        said = self.script(r, 'print("x\\n[FAIL] a_test\\n why\\n[ok] b\\ny"); raise SystemExit(1)')
        self.assertEqual(said, '[FAIL] a_test\n why\ndone: part: FAILED, '
                         'build/ci-logs/done-part.log\n')
        self.assertEqual((r.failed, r.unreached), (['part'], []))

    def test_known_skips_are_no_fault_of_a_test_run_and_are_told(self):
        r = self.run_()
        text = 'print("[SKIP] test linux-gcc a: no runner"); raise SystemExit(4)'
        Path(self.root, 'tools', 'check.py').write_text(text)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            r.script('part', ['check.py', 'test', 'a'], 30)
        self.assertIn('done: part: passed, but 1 skipped', said.getvalue())
        self.assertEqual((r.failed, r.unreached), ([], []))
        self.assertIn('FAILED', self.script(r, text))  # another script's 4 is a fault

    def test_a_script_is_stopped_at_its_time(self):
        r = self.run_()
        self.assertIn('not finished', self.script(r, 'import time; time.sleep(60)', 1.2))
        self.assertEqual((r.failed, r.unreached), ([], ['part']))

    def test_what_a_stopped_script_found_is_a_fault(self):
        r = self.run_()
        self.script(r, 'import time; print("[FAIL] a", flush=True); time.sleep(60)', 2.5)
        self.assertEqual((r.failed, r.unreached), (['part'], []))

    def test_nothing_starts_when_the_time_is_over(self):
        r = self.run_(0)
        self.script(r, 'open("ran", "w")')
        self.assertEqual(r.unreached, ['part'])

    def test_a_broken_new_seed_is_a_fault(self):
        def seeds(text):
            r = self.run_()
            Path(self.root, 'p.py').write_text(text)
            with contextlib.redirect_stdout(io.StringIO()):
                r.seeds([('a_test', [sys.executable, os.path.join(self.root, 'p.py')])])
            return r.failed
        self.assertEqual(seeds('import os; print(os.environ["VTR_SEEDS"] + ": 300 runs, and 2 '
                               'broke a rule: 5")'), ['a_test with new seeds'])
        # A test that asks for its own seeds may fail with others: that says nothing.
        self.assertEqual(seeds('print("300 runs, and 0 broke a rule"); raise SystemExit(1)'), [])

    def test_as_many_new_seeds_as_fit(self):
        def asked(*each, share=done.SEEDS):
            """The numbers of seeds, and what the run says; a seed of test N takes each[N] s."""
            now, counts = [0.0], []
            r = done.Run(self.root, 1000.0)

            def command(_what, cmd, seconds, env):
                first, last = map(int, env['VTR_SEEDS'].split('-'))
                takes = (last - first + 1) * cmd
                counts.append(last - first + 1)
                now[0] += min(takes, seconds)
                return (0 if takes <= seconds else None), ''
            r.command = command
            said = io.StringIO()
            with patch.object(done.time, 'monotonic', lambda: now[0]), \
                    contextlib.redirect_stdout(said):
                r.seeds([('t%d' % n, s) for n, s in enumerate(each)])
            self.assertLessEqual(now[0], share)
            return counts, r.seedless, said.getvalue()
        self.assertEqual(asked(0.01), ([10, 290], [], 'done: new seeds: t0 300\n'))
        self.assertEqual(asked(0.5)[0], [10, 40])  # 8 tenths of the 50 that 25 s hold
        self.assertEqual(asked(2.5), ([10], [], 'done: new seeds: t0 10\n'))
        self.assertEqual(asked(4), ([10], ['t0'], ''))
        # One that is too slow takes its share alone.
        self.assertEqual(asked(4, 0.01)[1:], (['t0'], 'done: new seeds: t1 300\n'))


class Whole(unittest.TestCase):
    """done.run over a stand-in for Run that notes what it is asked for."""

    def run_(self, picks, got, fails=(), left=300.0, mutations=0.0, known=frozenset()):
        steps = {it.key: s for it, s in picks}
        fitted = []
        c = types.SimpleNamespace(
            h={'linux-gcc': None}, names=['dns'], code={LIB + '/include/a.hpp'}, late=[],
            picks=[it for it, _ in picks], steps=steps, mutations=mutations,
            fit=fitted.append, searches=lambda root: [])
        r = types.SimpleNamespace(failed=[], unreached=[], asked=[], left=lambda: left,
                                  seeds=lambda tests: None)

        def script(what, cmd, seconds):
            r.asked.append((what, cmd[-1], seconds))
            if what in fails:
                r.failed.append(what)
        r.script, r.front = script, lambda names, known: done.Run.front(r, names, known)
        with patch.object(done, 'outcomes', return_value=got), \
                contextlib.redirect_stdout(io.StringIO()):
            missing, self.passed, front = done.run('/x', c, None, r, known)
        self.asked, self.fitted = r.asked, fitted
        return [it.name for it in missing], front

    def test_what_failed_before_runs_before_everything(self):
        picks = [(item('was_red'), 'failed'), (item('b'), 'component')]
        got = {'linux-gcc was_red': 'passed', 'linux-gcc b': 'passed'}
        self.assertEqual(self.run_(picks, got), ([], True))
        self.assertEqual(self.asked[0][:2], ('failed tests on linux-gcc', 'was_red'))
        self.assertEqual(sorted(self.asked[1:4]), [  # side by side
            ('checks without a build', 'check', 150), ('precheck', 'dns', 150),
            ('quoted test cases', 'cases', 150)])
        self.assertEqual([(what, last) for what, last, _ in self.asked[4:]], [
            ('users compiled', '45'), ('tests on linux-gcc', 'b')])
        self.assertEqual(self.fitted, [300.0])  # again, with the time that is left

    def test_without_a_result_it_is_missing(self):
        self.assertEqual(self.run_([(item('a'), 'own'), (item('b'), 'own')],
                                   {'linux-gcc b': 'notrun'})[0], ['a', 'b'])

    def test_only_the_check_before_that_failed_is_made_again(self):
        red, every = [(item('r'), 'failed')], set(done.BEFORE)
        for bad in every:
            self.assertFalse(self.run_(red, {}, fails=[bad])[1])
            self.assertEqual(self.passed, every - {bad})
            self.assertTrue(self.run_(red, {}, known=self.passed)[1])
            self.assertEqual([what for what, _, _ in self.asked],
                             ['failed tests on linux-gcc', bad])
            self.assertEqual(self.passed, every)
        self.assertTrue(self.run_(red, {}, fails=['failed tests on linux-gcc'])[1])
        self.assertEqual(self.passed, every)

    def test_what_passed_before_is_known_by_its_files(self):
        every, users = set(done.BEFORE), {'users compiled'}
        old = {'front': True, 'tree': 'T'}  # of a done.py that noted all four as one
        new = {'front': False, 'tree': 'T', 'passed': {
            'users compiled': 'C', 'quoted test cases': 'T'}}
        for rows, tree, code, want in (
                ([], 'T', 'C', set()), ([old], 'T', 'C', every), ([old], 'U', 'C', set()),
                ([dict(old, front=False)], 'T', 'C', set()),
                ([new], 'T', 'C', users | {'quoted test cases'}), ([new], 'U', 'C', users),
                ([new], 'U', 'D', set()),
                ([new, dict(new, passed={'precheck': 'T'})], 'T', 'C',
                 every - {'checks without a build'})):
            self.assertEqual(done.passed_before(rows, tree, code), want)

    def test_the_note_of_a_run_is_what_the_next_one_knows(self):
        content, known = {False: 'T', True: 'C'}, []
        with tempfile.TemporaryDirectory() as d:
            notes = Path(d, 'done.jsonl')

            def rows(*_):
                return [json.loads(line) for line in notes.read_text().splitlines()] \
                    if notes.exists() else []

            def run(root, c, db, r, before):
                known.append(before)
                return [], before | {'precheck', 'users compiled'}, False
            with patch.multiple(done, runs_of=rows, run=run, note_path=lambda root: str(notes),
                                Choice=lambda *a: types.SimpleNamespace(code=set(), left={}),
                                tell_choice=lambda *a: None, tell_end=lambda *a: 1), \
                    patch.multiple(done.check, configured_here=lambda p: True,
                                   refreshed=lambda p: True), \
                    patch.multiple(done.merge_state, out=lambda *a: 'word\n',
                                   content=lambda root, code=False: content[code]), \
                    patch.object(done.subprocess, 'run',
                                 return_value=types.SimpleNamespace(returncode=0)), \
                    patch.multiple(done.store, connect=lambda path: None,
                                   default_path=lambda root: None):
                for content[False] in ('T', 'T', 'U'):  # the same files, then another document
                    done.cmd_done(types.SimpleNamespace(plan=False), d)
        self.assertEqual(known, [set(), {'precheck', 'users compiled'}, {'users compiled'}])

    def test_what_is_known_leaves_its_time_to_the_tests(self):
        every = set(done.BEFORE)
        self.assertEqual([done.price_before(known) for known in (
            set(), {'precheck'}, every - {'users compiled'}, {'users compiled'}, every)],
            [195, 195, 45, 150, 0])

    def test_the_mutations_leave_the_tests_half_of_the_time(self):
        self.run_([(item('b'), 'own')], {}, left=100, mutations=180)
        self.assertEqual(self.asked[-1][2], 50)
        self.run_([(item('b'), 'own')], {}, left=300, mutations=20)
        self.assertEqual(self.asked[-1][2], 280)


class End(unittest.TestCase):
    def end(self, failed=(), unreached=(), missing=(), seconds=300, spent=0):
        c = types.SimpleNamespace(steps={'linux-gcc o': 'users'}, over=[item('o')], kept=0,
                                  callers=0, unread=set(), picks=[item('p')], late=[],
                                  on_purpose=['story'],
                                  contracts=['ask it'])
        r = types.SimpleNamespace(failed=list(failed), unreached=list(unreached),
                                  seedless=['slow'])
        said = []
        return done.tell_end(c, r, list(missing), seconds, spent, 600, said.append), said

    def test_the_answers(self):
        self.assertEqual(self.end()[0], 0)
        self.assertEqual(self.end(failed=['tests'])[0], 1)
        self.assertEqual(self.end(failed=['tests'], missing=[item('p')])[0], 1)
        self.assertEqual(self.end(unreached=['precheck'])[0], 3)

    def test_a_pick_without_a_result_is_not_passed(self):
        status, said = self.end(missing=[item('p')])
        self.assertEqual(status, 3)
        self.assertIn('not reached: 1 of 1 picks: p', said)
        self.assertTrue(said[-1].startswith('done: NOT FINISHED'))

    def test_over_the_ten_minutes(self):
        self.assertTrue(self.end(spent=400)[1][-1].endswith(
            'the feature has had 11 min 40 s of its 10 min 00 s, 1 min 40 s OVER'))
        self.assertNotIn('OVER', self.end(spent=300)[1][-1])

    def test_what_was_left_out(self):
        self.assertTrue(self.end()[1][0].startswith(
            'left out: 1 tests (1 of users); new seeds of slow, too slow for them; '
            'new seeds of story, which break rules on purpose; linux-clang'))
        self.assertTrue(self.end()[1][1].startswith('left to you, '))
        self.assertTrue(self.end()[1][1].endswith(': ask it'))


class Results(unittest.TestCase):
    def test_only_what_done_ran_here_now(self):
        with tempfile.TemporaryDirectory() as d:
            db = store.connect(os.path.join(d, 'h.db'))
            row = {'kind': 'ctest', 'preset': 'p', 'name': 'n', 'outcome': 'passed', 'seconds': 1}
            store.add_results(db, [
                dict(row, item='now', at=50, source='done', worktree=os.path.realpath(d)),
                dict(row, item='before', at=5, source='done', worktree=os.path.realpath(d)),
                dict(row, item='gate', at=50, source='check', worktree=os.path.realpath(d)),
                dict(row, item='elsewhere', at=50, source='done', worktree='/other')])
            self.assertEqual(done.outcomes(db, d, 10), {'now': 'passed'})

    def test_the_last_result_at_each_inputs(self):
        with tempfile.TemporaryDirectory() as d:
            db = store.connect(os.path.join(d, 'h.db'))
            row = {'kind': 'ctest', 'preset': 'p', 'name': 'n', 'item': 'n', 'seconds': 1,
                   'source': 'done'}
            store.add_results(db, [
                dict(row, at=at, fingerprint=fp, outcome=outcome) for at, fp, outcome in (
                    (3, 'A', 'passed'), (1, 'A', 'failed'), (4, 'A', 'notrun'),
                    (5, 'B', 'failed'), (6, '', 'passed'), (7, None, 'passed'))])
            self.assertEqual(done.at_inputs(db), {('n', 'A'): 'passed', ('n', 'B'): 'failed'})


if __name__ == '__main__':
    unittest.main()
