#!/usr/bin/env python3
"""../../suite_all.py with programs that are made up here: which steps run, in which order and with
which words, what ends them, and what is told of a computer that lacks something. Nothing is built
or measured.

Usage: suite_all_test.py
"""
import contextlib
import io
import os
import signal
import stat
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import suite  # noqa: E402
import suite_all  # noqa: E402

ALL = ['suite.py', 'suite_check.py', 'connections.py', 'suite.py']


class AllTest(unittest.TestCase):
    """`stale` has the names of the programs that are to be built, and `status` how one of the
    suite's programs ends."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = os.path.join(temporary.name, 'all')
        self.bench = os.path.join(temporary.name, 'bench')
        self.stale, self.status, self.ran, self.digests = set(), {}, [], 'one'
        for where, name, new in (
                (suite, 'not_built', lambda program: self.why('load')),
                (suite, 'stale', lambda name, its: self.why(its.name)),
                (suite, 'digest', lambda name: self.digests + name),
                (suite_all, 'missing', lambda *_: [])):
            self.addCleanup(setattr, where, name, getattr(where, name))
            setattr(where, name, new)

    def why(self, name):
        return name + ' is old' if name in self.stale else ''

    def go(self, *words):
        """What it says; self.ran gets the programs that it ran."""
        self.ran = []

        def run(command):
            self.ran.append(command[1:] if command[1] != '-u' else command[2:])
            if 'build' in command[1] or 'check.py' in command[1]:
                self.stale.discard(self.builds(command))
            return self.status.get(os.path.basename(self.ran[-1][0]), 0)
        its = suite_all.asked_for([self.folder, '--division', '1/1/1', *words])
        os.makedirs(its.folder, exist_ok=True)
        its.run = run
        with contextlib.redirect_stdout(io.StringIO()) as said:
            its.go()
        return said.getvalue()

    @staticmethod
    def builds(command):
        return 'vtr' if command[-1] == 'shop' else command[-1]

    def names(self):
        return [os.path.basename(command[0]) for command in self.ran]

    def test_the_steps_come_in_their_order_with_the_same_division(self):
        said = self.go('--ways', 'h2', '--rows', 'me,db', '--starts', '5')
        self.assertEqual(self.names(), ALL)
        trial, check, connections, measure = self.ran
        self.assertEqual(trial[4:], ['--try', '--rows', 'all', '--division', '1/1/1'])
        self.assertEqual(check[2:], ['--servers', 'vtr,tokio,aspnet'])
        self.assertEqual(connections[4:], ['--division', '1/1/1'])
        self.assertEqual(measure[1:], [
            os.path.join(self.folder, 'measure-h2-me-db'), '--servers', 'vtr,tokio,aspnet',
            '--division', '1/1/1', '--ways', 'h2', '--starts', '5', '--rows', 'me,db'])
        self.assertIn('The page is %s/measure-h2-me-db/page.txt.' % self.folder, said)

    def test_the_baseline_is_by_all_five_ways(self):
        self.go('--only', 'measure')
        self.assertIn('http1,https,h2c,h2,h3', self.ran[-1])
        self.assertEqual(self.ran[-1][1], os.path.join(self.folder, 'measure'))

    def test_one_way_a_night_uses_what_the_first_steps_found(self):
        self.go('--ways', 'h2')
        self.assertEqual(self.names(), ALL)
        self.go('--ways', 'h3')
        self.assertEqual(self.names(), ALL[2:])  # connections.py goes on in its own folder
        self.assertEqual(self.ran[-1][1], os.path.join(self.folder, 'measure-h3'))

    def test_a_try_goes_through_all_steps_in_folders_of_its_own(self):
        os.makedirs(os.path.join(self.folder, 'try-connections'))
        found = os.path.join(self.folder, 'try-connections/settings.json')
        with open(found, 'w', encoding='utf-8'):
            pass
        for words, rows, its in ((['--try'], 'me,db,connections', 'try-measure'),
                                 (['--try', '--rows', 'buy'], 'buy', 'try-measure-buy')):
            said = self.go(*words)
            self.assertEqual(self.names(), ALL)
            trial, check, connections, measure = self.ran
            self.assertEqual(trial[5:7], ['--rows', rows])
            self.assertEqual(check[4:], ['--rows', rows])
            self.assertEqual((connections[1], connections[-1]),
                             (os.path.join(self.folder, 'try-connections'), '--try'))
            self.assertEqual(measure[1], os.path.join(self.folder, its))
            self.assertIn('--try', measure)
            self.assertEqual(measure[-2:], ['--settings', found])
            self.assertIn('The page is %s/%s/page.txt.' % (self.folder, its), said)
        self.go()  # what was tried with some rows is no trial of all
        self.assertEqual(self.names(), ALL)

    def test_the_measurement_has_the_settings_that_were_found(self):
        os.makedirs(os.path.join(self.folder, 'connections'))
        found = os.path.join(self.folder, 'connections/settings.json')
        with open(found, 'w', encoding='utf-8'):
            pass
        self.go('--only', 'measure')
        self.assertEqual(self.ran[0][-2:], ['--settings', found])

    def test_a_step_is_left_out_by_a_word(self):
        self.go('--without', 'trial,connections')
        self.assertEqual(self.names(), ['suite_check.py', 'suite.py'])
        self.go('--only', 'connections')
        self.assertEqual(self.names(), ['connections.py'])
        self.assertNotIn('The page is', self.go('--only', 'build'))
        self.assertEqual(self.ran, [])

    def test_nothing_comes_after_a_step_that_failed(self):
        for name, ran in (('suite.py', ALL[:1]), ('suite_check.py', ALL[:2]),
                          ('connections.py', ALL[1:3])):
            self.status = {name: 1}
            with self.assertRaisesRegex(suite_all.Stopped, 'ended with 1.*--without') as why:
                self.go()
            self.assertEqual(why.exception.status, 1)
            # What passed before is not made again, and what failed is.
            self.assertEqual(self.names(), ran)
        self.status = {}
        self.go()
        self.assertEqual(self.names(), ALL[2:])

    def test_a_program_that_was_built_anew_is_tried_anew(self):
        self.go('--only', 'trial,check')
        before = [command[1] for command in self.ran]
        self.assertIn('It passed with these programs', self.go('--only', 'trial,check'))
        self.assertEqual(self.ran, [])
        self.digests = 'two'
        self.go('--only', 'trial,check')
        self.assertEqual(self.names(), ALL[:2])
        self.assertFalse(set(before) & {command[1] for command in self.ran})

    def test_what_is_old_is_built_and_nothing_else(self):
        self.stale = {'load', 'tokio-techempower'}
        self.go('--only', 'build')
        root = suite.ROOT + '/'
        self.assertEqual([[word.removeprefix(root) for word in command] for command in self.ran], [
            ['tools/check.py', 'build', '-p', 'linux-clang-shipped', 'load'],
            ['benchmarks/suite/servers/build.py', 'tokio-techempower']])
        self.assertIn('Nothing was to be built', self.go('--only', 'build'))

    def test_a_build_that_fails_or_changes_nothing_ends_it(self):
        self.stale, self.status = {'tokio'}, {'build.py': 1}
        with self.assertRaisesRegex(suite_all.Stopped, 'build.py tokio ended with 1'):
            self.go()
        self.assertEqual(self.names(), ['build.py'])
        self.stale, self.status = {'tokio'}, {}
        self.builds = lambda command: 'nothing'
        with self.assertRaisesRegex(suite_all.Stopped, 'still not right:\n  tokio is old'):
            self.go()

    def test_what_is_wrong_in_the_words_is_told_before_any_step(self):
        for words in (['--without', 'nothing'], ['--only', 'trial,trial'], ['--ways', 'http9'],
                      ['--rows', 'nothing'], ['--division', '9/9/9'], ['--starts', '0'],
                      ['--servers', 'other']):
            with self.assertRaises(suite.Cannot):
                suite_all.asked_for([self.folder, *words])


class MissingTest(unittest.TestCase):
    """What is told of a computer that has not got everything."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.bench = temporary.name
        self.lacks, self.no_sdk, self.speaks = {}, '', True
        for where, name, new in (
                (suite.database, 'folder', lambda: self.bench),
                (suite_all, 'ROOT', self.bench),
                (suite.conformance.asking, 'can', lambda way: self.speaks),
                (suite_all, 'lacking',
                 lambda path, _: self.lacks.get(os.path.basename(path), [])),
                (suite_all.dotnet_sdk, 'why_not', lambda: self.no_sdk)):
            self.addCleanup(setattr, where, name, getattr(where, name))
            setattr(where, name, new)
        self.quic = [os.path.join(os.path.dirname(its.program), 'libmsquic.so.2')
                     for _, its in suite_all.programs_for(['aspnet'])]
        for file in ('debs/usr/lib/postgresql/16/bin/postgres', 'debs/usr/bin/memcached',
                     'cargo/bin/cargo', 'debs/usr/lib/x86_64-linux-gnu/libmsquic.so.2', *self.quic):
            os.makedirs(os.path.dirname(os.path.join(self.bench, file)), exist_ok=True)
            with open(os.path.join(self.bench, file), 'w', encoding='utf-8'):
                pass

    def told(self, *stale, servers=('vtr', 'tokio', 'aspnet'), ways=('http1',)):
        todo = [(its, 'old') for _, its in suite_all.programs_for(servers) if its.name in stale]
        return suite_all.missing(list(servers), list(ways), todo)

    def test_nothing_is_missing_where_all_is_there(self):
        self.assertEqual(self.told('tokio', ways=['h3']), [])

    def test_each_thing_is_named_with_the_way_to_get_it(self):
        for file, stale, says in (
                ('debs/usr/bin/memcached', (), 'the databases: '),
                ('cargo/bin/cargo', ('tokio-techempower',), "Tokio's server: "),
                ('debs/usr/lib/x86_64-linux-gnu/libmsquic.so.2', ('aspnet-techempower',),
                 "ASP.NET Core's server by HTTP/3: "),
                (self.quic[1], (), "ASP.NET Core's server by HTTP/3: ")):
            path = os.path.join(self.bench, file)
            os.rename(path, path + '.away')
            (line,) = self.told(*stale)
            self.assertEqual(line, '%s%s is not there: %s' % (says, path, suite_all.INSTALLS))
            os.rename(path + '.away', path)
        os.remove(os.path.join(self.bench, 'cargo/bin/cargo'))
        self.assertEqual(self.told(), [])  # Tokio's server is built, so nobody needs Rust
        self.speaks = False
        self.assertEqual(self.told(), [])
        self.assertRegex(self.told(ways=['h3'])[0], 'a curl that speaks it is not there')

    def test_a_library_of_the_system_that_is_not_there_is_named(self):
        self.lacks = {'postgres': ['libicuuc.so.74', 'libnuma.so.1']}
        (line,) = self.told()
        self.assertIn('postgres needs libicuuc.so.74, libnuma.so.1, which is not there', line)

    def test_a_shop_on_dotnet_without_an_sdk_is_told_with_both_ways_out(self):
        self.no_sdk = 'it takes a newer SDK'
        for name in ('aspnet', 'aspnet-techempower'):
            (line,) = self.told(name)
            self.assertTrue(line.startswith('it takes a newer SDK: install a newer SDK, or copy '
                                            'both shops from the PC, where '), line)
            self.assertIn('tar -C build/suite -czf dotnet-shops.tar.gz aspnet/publish/shop/'
                          'release_linux-x64 aspnet-techempower/publish/techempower/'
                          'release_linux-x64\n', line)
            self.assertIn('tar -C build/suite -xzf dotnet-shops.tar.gz\n', line)
        self.assertEqual(self.told(), [])  # both are there, so nobody needs an SDK
        self.no_sdk = ''
        self.assertEqual(self.told('aspnet'), [])

    def test_the_brief_has_the_place_that_the_messages_name(self):
        file, heading = suite_all.INSTALLS.split(', ')
        with open(os.path.join(suite.ROOT, file), encoding='utf-8') as f:
            self.assertIn('\n## %s\n' % heading.strip('"'), f.read())


class ProgramTest(unittest.TestCase):
    """The real run_it() and lacking()."""

    def test_libraries_that_are_not_there_are_seen(self):
        self.assertEqual(suite_all.lacking(sys.executable, ''), [])
        with tempfile.TemporaryDirectory() as folder:
            ldd = os.path.join(folder, 'ldd')
            with open(ldd, 'w', encoding='utf-8') as f:
                f.write('#!/bin/sh\necho "\tlibone.so => not found"\necho "\tlibc.so.6 => /x"\n')
            os.chmod(ldd, stat.S_IRWXU)
            path = os.environ['PATH']
            self.addCleanup(os.environ.__setitem__, 'PATH', path)
            os.environ['PATH'] = folder + ':' + path
            self.assertEqual(suite_all.lacking('any', ''), ['libone.so'])

    def test_ctrl_c_and_a_stop_wait_for_the_program_that_runs(self):
        slow = ('import os, signal, time\n'
                'def end(which, _):\n'
                '    time.sleep(0.6)\n'  # as the servers and databases take to end
                '    os.write(1, b"ended by %d\\n" % which)\n'
                '    os._exit(130)\n'
                'assert signal.getsignal(signal.SIGINT) is signal.default_int_handler\n'
                'signal.signal(signal.SIGINT, end)\n'
                'signal.signal(signal.SIGTERM, end)\n'
                'print("ready", flush=True)\n'
                'time.sleep(15)\n')
        outer = ('import sys; sys.path.insert(0, %r); import suite_all\n'
                 'sys.exit(suite_all.run_it([sys.executable, "-c", %r]))' % (
                     os.path.join(HERE, '../..'), slow))
        for which, everybody in ((signal.SIGINT, True), (signal.SIGTERM, False)):
            with subprocess.Popen([sys.executable, '-c', outer], stdout=subprocess.PIPE, text=True,
                                  start_new_session=True) as program:
                self.assertEqual(program.stdout.readline(), 'ready\n')
                began = time.monotonic()
                # A terminal sends Ctrl+C to both.
                (os.killpg if everybody else os.kill)(program.pid, which)
                said = program.stdout.read()
                self.assertEqual((said, program.wait()), ('ended by %d\n' % which, 130))
                self.assertLess(time.monotonic() - began, 10)


if __name__ == '__main__':
    unittest.main()
