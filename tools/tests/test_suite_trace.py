"""benchmarks/suite/suite_trace.py, over stand-ins for the server, the load tool and the profilers.
Mutations: tools/tests/suite_trace_mutations.json."""
import argparse
import concurrent.futures
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import time
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'benchmarks/suite'))
import database  # noqa: E402
import suite_trace  # noqa: E402

suite = suite_trace.suite


class Words(unittest.TestCase):
    def test_a_rate_is_a_share_a_number_or_all(self):
        self.assertEqual([suite_trace.rate_of(text) for text in ('50%', '95%', '1', 'full')],
                         [('share', 50), ('share', 95), ('rate', 1), ('full', None)])
        for text in ('0%', '96%', '0', '-5', '%', '', '5.5', '50 %', 'half'):
            with self.assertRaises(argparse.ArgumentTypeError, msg=text):
                suite_trace.rate_of(text)

    def test_the_server_that_compiles_while_it_runs_is_warmed_up_longer(self):
        times = [suite_trace.asked_for(words).warm_up for words in (
            ['vtr'], ['tokio'], ['aspnet'], ['aspnet', '--warm-up', '5'])]
        self.assertEqual(times, [10, 10, 120, 5])

    def test_short_names_keep_what_tells_functions_apart(self):
        long = 'a::reader<b::stream<int, c<1> >, 5>::'
        for name, want in {
                long + 'next(int) const': 'a::reader<..>::next(int) const',
                long + 'close() [clone .resume]': 'a::reader<..>::close() [clone .resume]',
                'bool x::operator<(int)': 'bool x::operator<(int)',
                'y<z>::operator->() const': 'y<..>::operator->() const',
                'auto f<int>(int)->g<h>': 'auto f<..>(int)->g<..>',
                'f(%s)' % ', '.join(12 * ['int']): 'f(..)',
                '(anonymous namespace)::f(int)': '(anonymous namespace)::f(int)',
                '<a::Task<b::S<u8>> as c::Future<d>>::poll': '<a::Task<..> as c::Future<..>>::poll',
                'a::run::<b::S<c>>::{closure#0}': 'a::run::<..>::{closure#0}',
                '[no name in libc.so.6]': '[no name in libc.so.6]'}.items():
            self.assertEqual(suite_trace.short(name), want)
        cut = suite_trace.short('begin' + 500 * 'x' + 'end')
        self.assertLess(len(cut), 140)
        self.assertTrue(cut.startswith('begin') and cut.endswith('end'))


class Page(unittest.TestCase):
    def lines(self, **more):
        about = {'server': 'vtr', 'scenario': 'browse', 'way': 'h2', 'system': 'Linux',
                 'rate': 1200, 'rate is': '', 'seconds': 10, 'profiler': 'samples', **more}
        functions = [('[the kernel]', 3.0, '[the kernel]'), ('ask()', 1.0, 'C:\\x\\shop.exe')] + [
            ('f%d()' % i, 0.02, 'shop') for i in range(50)]
        load = {'report': 'THE REPORT'}
        counted = {'runs': [{'right': 77}], 'asked': {'seconds': 28}}
        return suite_trace.page(about, {'lost': 4}, functions, ['OF THE KERNEL'], load,
                                [('core', {'AMD_INSTRUCTIONS': 1000, 'AMD_CYCLES': 2000}, counted)])

    def test_the_functions_and_the_load_stand_side_by_side(self):
        lines = self.lines()
        self.assertEqual(lines[0], 'vtr, browse by HTTP/2 on Linux, 1200 requests a second')
        self.assertIn('  60.0 %    3.000  [the kernel]', lines)
        self.assertIn('  20.0 %    1.000  ask()  (shop.exe)', lines)
        self.assertIn('   8.8 %    0.440  22 more, in functions.csv', lines)
        self.assertIn('4 samples were lost', lines)
        self.assertIn('THE REPORT', lines)
        self.assertEqual(lines[lines.index("THE KERNEL'S PART") + 1], 'OF THE KERNEL')
        self.assertTrue(any('77 right answers in 28 s' in line for line in lines))
        self.assertTrue(any(line.split()[-1] == '0.50' for line in lines if line))

    def test_without_a_rate_it_says_so(self):
        self.assertIn('as many requests as it can answer', self.lines(rate=None)[0])


class Fake(unittest.TestCase):
    """A trace whose server, load tool and profilers are stand-ins."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.addCleanup(os.sched_setaffinity, 0, os.sched_getaffinity(0))
        for obj, name, value in [
                (suite_trace, 'LEAD', 0), (suite_trace.lock, 'held', lambda: False),
                (suite, 'not_built', lambda _: ''), (suite_trace, 'stale', lambda _: ''),
                (suite, 'one_of_each_core', lambda _: 4 * [min(os.sched_getaffinity(0))])]:
            patch = mock.patch.object(obj, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def trace(self, *words):
        made = suite_trace.Trace(suite_trace.asked_for(
            ['vtr', '--folder', str(self.root / 'new'), '--division', '1/1/2', *words]))
        self.assertFalse(made.said.windows)  # one of them changes this whole program
        return made

    def refused(self, trace):
        with self.assertRaises(suite.Cannot) as why:
            trace.look()
        self.assertFalse((self.root / 'new').exists())
        return str(why.exception)


class Refusals(Fake):
    def test_a_way_that_the_server_has_not_got_there_is_refused(self):
        with mock.patch.object(suite, 'one_of_each_core', lambda _: [0, 1, 2, 3, 4, 5, 6, 7]), \
                mock.patch.object(suite.SERVERS['vtr'], 'most', {'h3': 1}):
            trace = self.trace('--way', 'h3', '--division', '2/2/4')
            self.assertIn('speaks HTTP/3 on 1 processor', self.refused(trace))

    def test_vtune_that_is_not_there_is_refused_with_its_commands(self):
        with mock.patch.object(suite_trace.vtune, 'vtune_path',
                               mock.Mock(side_effect=ValueError('not found'))):
            self.assertEqual(self.trace().by, 'samples')
            text = self.refused(self.trace('--with', 'vtune', '--seconds', '7'))
        self.assertIn('-target-pid PID -duration 7', text)
        self.assertIn('-report hotspots', text)
        self.assertIn('process=shop', text)

    def test_vtune_that_is_there_is_taken(self):
        with mock.patch.object(suite_trace.vtune, 'vtune_path', lambda _: '/opt/vtune'):
            self.assertEqual(self.trace().by, 'vtune')

    def test_each_system_has_its_own_profilers(self):
        self.assertIn('uProf sees the servers on Windows alone',
                      self.refused(self.trace('--with', 'uprof')))
        self.assertIn('--windows', self.refused(self.trace('--with', 'samples', '--counters',
                                                           'core')))

    def test_only_vtr_on_linux_counts_its_operations(self):
        trace = self.trace('--count-operations', '--with', 'samples')
        trace.said.server = 'tokio'
        self.assertIn('only its rings count', self.refused(trace))
        trace.said.server, trace.said.windows, trace.by = 'vtr', True, 'uprof'
        self.assertIn('only its rings count', self.refused(trace))

    def test_the_program_that_counts_is_built_by_its_own_name(self):
        trace = self.trace('--count-operations', '--with', 'samples')
        self.assertTrue(trace.program.endswith('/vtr/shop/shop_counted'))
        with mock.patch.object(suite_trace, 'stale', lambda row: 'old: ' + row.target):
            self.assertIn('build -p linux-clang-shipped shop_counted', self.refused(trace))

    def test_net_on_windows_is_refused_since_its_functions_would_have_no_names(self):
        trace = self.trace()
        trace.said.server, trace.said.windows, trace.by = 'aspnet', True, 'uprof'
        self.assertIn('On Linux they are there', self.refused(trace))

    def test_nothing_starts_while_somebody_measures(self):
        with mock.patch.object(suite_trace.lock, 'held', lambda: True), \
                mock.patch.object(suite_trace.lock, 'state', lambda: 'the baseline (pid 1)'):
            self.assertIn('the baseline', self.refused(self.trace('--with', 'samples')))

    def test_an_old_program_is_refused_with_what_builds_it(self):
        with mock.patch.object(suite_trace, 'stale', lambda row: 'old: ' + row.target):
            self.assertIn('build -p linux-clang-shipped shop',
                          self.refused(self.trace('--with', 'samples')))

    def test_the_databases_machine_is_taken_before_anything_is_made(self):
        trace = self.trace('--with', 'samples', '--databases', 'qemu')
        with mock.patch.object(suite.place, 'take', side_effect=database.Missing('gone')) as take, \
                mock.patch.object(trace, 'about', side_effect=AssertionError), \
                self.assertRaisesRegex(database.Missing, 'gone'):
            trace.run()
        take.assert_called_once_with('qemu', False)
        self.assertFalse(os.path.exists(trace.folder))

    def test_a_folder_with_files_is_left_alone(self):
        trace = self.trace('--with', 'samples')
        os.makedirs(trace.folder)
        Path(trace.folder, 'page.txt').write_text('an earlier one')
        with self.assertRaisesRegex(suite.Cannot, 'has files already'):
            trace.look()


class Runs(Fake):
    def run_trace(self, *words, profile=None, rate=900):
        """The options of each load, and the folder. A load ends when its profile has; with
        `profile`, without waiting for that."""
        trace, loads = self.trace('--with', 'samples', *words), []
        shop = types.SimpleNamespace(server=types.SimpleNamespace(pid=os.getpid()))
        watched = {'load': threading.Event(), 'calls': threading.Event()}

        def load(_, name, seconds, *options):
            loads.append((name, options))
            self.lasted[name] = seconds
            if name in watched and profile is None and not watched[name].wait(60):
                raise AssertionError('nobody watched this load')
            if name == 'load' and self.fails:
                raise suite.Cannot('the load is not what was asked for')
            return {'asked': {'rate': rate, 'seconds': 20}, 'report': 'measured',
                    'runs': [{'done_in_time': 60000}],
                    'missing': self.hidden if name == 'search' else ''}

        def watch(pid, seconds, over):
            end = time.process_time() + 0.05  # of which the kernel keeps hundredths
            while time.process_time() < end:
                pass
            over()
            watched['load'].set()
            return {'seconds': 2.0}, [('ask()', 2.0, 'shop')]

        def watch_calls(pid, seconds, known, over):
            over()
            watched['calls'].set()
            return {'of': pid, 'for': seconds, 'known': known}
        with mock.patch.object(trace, 'running', lambda: contextlib.nullcontext(shop)), \
                mock.patch.object(suite_trace.calls, 'numbers', side_effect=self.numbers), \
                mock.patch.object(suite_trace.calls, 'watch', watch_calls), \
                mock.patch.object(suite_trace.calls, 'lines', lambda *given: [
                    'CALLS %s at %d, held: %s' % given]), \
                mock.patch.object(trace, 'load', load), \
                mock.patch.object(trace, 'about', lambda: {
                    'server': 'vtr', 'scenario': 'browse', 'way': 'http1', 'system': 'Linux',
                    'profiler': 'samples', 'seconds': 10}), \
                mock.patch.object(suite_trace.sampling, 'watch', profile or watch), \
                contextlib.redirect_stdout(io.StringIO()):
            trace.run()
        return loads, Path(trace.folder)

    fails, hidden, lasted = False, '', {}
    numbers = suite_trace.calls.CannotName('no numbers here'),

    def test_without_the_events_numbers_the_page_has_what_the_system_counts(self):
        loads, folder = self.run_trace('--rate', '70')
        page = (folder / 'page.txt').read_text()
        self.assertEqual(loads[-1][0], 'load')
        self.assertIn('for a request: a thread slept', page)
        self.assertIn('not divided by system call: no numbers here', page)
        told = json.loads((folder / 'trace.json').read_text())
        # Asking for the time is a system call: all of the 50 ms may fall to the kernel's side.
        self.assertGreater(told['the system counted']['own code'] +
                           told['the system counted']['kernel'], 0)
        self.assertIsNone(told['system calls'])

    def test_a_shop_that_counts_is_looked_at_before_and_after(self):
        rings = suite_trace.ring_counts
        size = 2 * len(rings.REASONS) + rings.OPCODES
        with mock.patch.object(rings, 'now', side_effect=[
                size * [10], [10, 6010, *(size - 2) * [10]]]) as now:
            _, folder = self.run_trace('--rate', '70', '--count-operations')
        self.assertEqual([call.args for call in now.call_args_list],
                         2 * [(str(folder / 'ring-counts'),)])
        its = json.loads((folder / 'trace.json').read_text())['the system counted']
        self.assertEqual(its['its rings']['enters']['poll'], 6000)
        # 3,000 answers a second, in the seconds between the two looks.
        self.assertIn('its rings, for a request: %s calls' % suite_trace.kernel_side.each(
            6000, 3000 * its['seconds']), (folder / 'page.txt').read_text())

    def test_with_them_the_calls_are_watched_under_a_load_of_their_own(self):
        for rate, options, held in (('70', ('--rate', '70'), True), ('full', (), False)):
            self.numbers = [{'a': 1}]
            loads, folder = self.run_trace('--rate', rate, '--seconds', '7')
            self.assertEqual(loads[-1], ('calls', options))
            self.assertGreaterEqual(self.lasted['calls'], suite_trace.calls.seconds_for(7)
                                    + suite_trace.SLACK)
            found = {'of': os.getpid(), 'for': 7, 'known': {'a': 1}}
            page = (folder / 'page.txt').read_text()
            self.assertIn('CALLS %s at 3000, held: %s' % (found, held), page)
            self.assertNotIn('not divided', page)
            self.assertEqual(json.loads((folder / 'trace.json').read_text())['system calls'], found)
            self.setUp()

    def test_on_a_busy_computer_the_warm_up_tells_about_the_rate_and_the_page_says_so(self):
        self.hidden = 'the server stood in line'
        loads, folder = self.run_trace('--rate', '25%', '--warm-up', '20')
        self.assertEqual(loads[-1], ('load', ('--rate', '750')))
        self.assertIn('25 % of the most that it answered before', (folder / 'page.txt').read_text())

    def test_the_profile_is_taken_at_the_rate_that_was_found(self):
        loads, folder = self.run_trace('--rate', '50%')
        self.assertEqual(loads, [('warm-up', ()), ('search', ('--server-cpu', '50')),
                                 ('load', ('--rate', '900'))])
        self.assertEqual(json.loads((folder / 'trace.json').read_text())['rate'], 900)
        self.assertIn('ask(),2.0000,shop', (folder / 'functions.csv').read_text())
        self.assertIn('measured', (folder / 'page.txt').read_text())

    def test_a_given_rate_and_full_load_need_no_search(self):
        self.assertEqual(self.run_trace('--rate', '70')[0][1:], [('load', ('--rate', '70'))])
        self.setUp()
        self.assertEqual(self.run_trace('--rate', 'full')[0][1:], [('load', ())])

    def test_a_load_that_ended_first_is_no_load_of_the_profile(self):
        begun, submit = [], concurrent.futures.ThreadPoolExecutor.submit

        def kept(*given):
            begun.append(submit(*given))
            return begun[-1]

        def slow(pid, seconds, over):
            begun[-1].result(60)
            over()
            return {}, []
        with mock.patch.object(concurrent.futures.ThreadPoolExecutor, 'submit', kept), \
                self.assertRaisesRegex(suite.Cannot, 'ended before the profiler'):
            self.run_trace(profile=slow)

    def test_a_load_that_failed_leaves_no_page(self):
        self.fails = True
        with self.assertRaisesRegex(suite.Cannot, 'not what was asked for'):
            self.run_trace()
        self.assertFalse((self.root / 'new/page.txt').exists())

    def test_a_load_without_an_answer_in_time_is_none_to_take_a_profile_of(self):
        trace = self.trace('--with', 'samples')
        os.makedirs(trace.folder)
        load = {'missing': '', 'asked': {'protocol': 'HTTP/3', 'tls': True, 'seconds': 4},
                'runs': [{'went_wrong': 0, 'right': 9, 'done_in_time': 0, 'rest_seconds': 2.0}]}
        shop = types.SimpleNamespace(address=lambda way: ['http://127.0.0.1:1'])

        def run(words, **_):
            Path(words[words.index('--result') + 1]).write_text('made')
        with mock.patch.object(suite_trace.subprocess, 'run', run), \
                mock.patch.object(suite_trace.readable, 'read', lambda _: {'loads': [load]}):
            with self.assertRaisesRegex(suite.Cannot, 'nothing by HTTP/3 in 4 s; its last answers'):
                trace.load(shop, 'load', 4)
            load['runs'][0]['done_in_time'] = 1
            self.assertEqual(trace.load(shop, 'again', 4), load)


class Exit(unittest.TestCase):
    def ends(self, why):
        said = io.StringIO()
        with mock.patch.object(suite_trace, 'asked_for', side_effect=why), \
                mock.patch.object(suite_trace.signal, 'signal'), \
                contextlib.redirect_stderr(said):
            return suite_trace.main(), said.getvalue()

    def test_a_stop_by_the_person_is_no_error_whoever_noticed_it(self):
        for why in (KeyboardInterrupt(), InterruptedError('SIGTERM received')):
            self.assertEqual(self.ends(why), (130, '\nsuite_trace: ended by you\n'))

    def test_an_error_is_told_and_exits_with_2(self):
        self.assertEqual(self.ends(OSError('no such drive')), (2, 'suite_trace: no such drive\n'))


class Start(Fake):
    def started(self, server, *words):
        """What the server was started with."""
        trace = suite_trace.Trace(suite_trace.asked_for(
            [server, '--folder', str(self.root / 'new'), '--division', '1/1/2', '--with',
             'samples', *words]))
        seen = []

        def start(shop):
            seen.append((shop.data.more, shop.settings, dict(shop.environment),
                         shop.data.cold))
        with mock.patch.object(suite.Measured, 'start', start), \
                mock.patch.object(suite.Measured, 'stop', lambda _: None):
            with trace.running():
                pass
        return seen[0]

    def test_techempowers_tests_have_their_database(self):
        more, settings, _, cold = self.started('tokio', '--scenario', 'db')
        self.assertEqual((more, settings, cold), (database.TECHEMPOWER, [], database.COLD))
        more, settings, _, cold = self.started('tokio', '--seconds', '60', '--warm-up', '10')
        self.assertEqual((more, settings), ({}, ['--connections', '20']))
        # 60,000 a second for 10 + 30 + 75 s and 105 s for the system calls, and each twentieth
        # takes a session of its own.
        self.assertEqual(cold, 660_000)

    def test_the_shop_that_counts_is_told_where(self):
        self.assertEqual(self.started('vtr', '--count-operations')[2].get('VTR_RING_COUNTS'),
                         str(self.root / 'new/ring-counts'))
        self.assertNotIn('VTR_RING_COUNTS', self.started('vtr')[2])

    def test_net_writes_the_names_of_what_it_compiles(self):
        self.assertEqual(self.started('aspnet')[2].get('DOTNET_PerfMapEnabled'), '1')
        self.assertNotIn('DOTNET_PerfMapEnabled', self.started('tokio')[2])


if __name__ == '__main__':
    unittest.main()
