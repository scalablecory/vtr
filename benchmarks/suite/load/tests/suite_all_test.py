#!/usr/bin/env python3
"""../../suite_all.py with programs that are made up here: which steps run, in which order and with
which words, what ends them, and what is told of a computer that lacks something. Nothing is built
or measured.

Usage: suite_all_test.py
"""
import contextlib
import io
import os
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import installed  # noqa: E402
import suite  # noqa: E402
import suite_all  # noqa: E402
import suite_check  # noqa: E402

ALL = ['suite_contract.py', 'suite.py', 'suite_check.py', 'connections.py', 'suite.py']
# With --try the last two are each ended in the middle and go on, the last in a run of its own.
TRIED = [*ALL[:3], 'connections.py', 'connections.py', 'suite.py', 'suite.py', 'suite.py']


def write(path, text=''):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8') as f:
        f.write(text)
    os.chmod(path, stat.S_IRWXU)


def made_up_system(test):
    """A folder that installed.py takes for the system until the test ends, with all that apt
    brings. Its bin comes first on the PATH, and its lib is where the loader looks first."""
    temporary = tempfile.TemporaryDirectory()
    test.addCleanup(temporary.cleanup)
    root = temporary.name
    for file in ('usr/lib/postgresql/16/bin/postgres', 'usr/bin/memcached', 'bin/cargo'):
        write(os.path.join(root, file))
    write(root + '/bin/rustup', '#!/bin/sh\n[ "$*" = "toolchain list" ] && '
                                'echo "1.101.0-x86_64-unknown-linux-gnu (default)"\n')
    # Any library can stand for it: only its name is asked for.
    os.makedirs(root + '/lib')
    code = 'int none;'
    subprocess.run(['cc', '-shared', '-x', 'c', '-', '-o', root + '/lib/libmsquic.so.2.6.5'],
                   input=code, text=True, check=True)
    os.symlink('libmsquic.so.2.6.5', root + '/lib/libmsquic.so.2')
    test.addCleanup(setattr, installed, 'SYSTEM', installed.SYSTEM)
    installed.SYSTEM = root
    patch = mock.patch.dict(os.environ, {'PATH': '%s/bin:%s' % (root, os.environ['PATH']),
                                         'LD_LIBRARY_PATH': root + '/lib'})
    patch.start()
    test.addCleanup(patch.stop)
    return root


class AllTest(unittest.TestCase):
    """`stale` has the names of the programs that are to be built, and `status` how one of the
    suite's programs ends."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = os.path.join(temporary.name, 'all')
        self.bench = os.path.join(temporary.name, 'bench')
        self.stale, self.status, self.ran, self.digests = set(), {}, [], 'one'
        # How a program does that is ended in the middle, and whether it had made a start.
        self.after_ctrl_c, self.keeps, self.makes = 130, True, True
        for where, name, new in (
                (suite, 'not_built', lambda program: self.why('load')),
                (suite, 'stale', lambda name, its: self.why(its.name)),
                (suite, 'digest', lambda name: self.digests + name),
                (suite_all, 'missing', lambda *_: [])):
            self.addCleanup(setattr, where, name, getattr(where, name))
            setattr(where, name, new)
        self.refused, self.folders = [], []  # by its name, and those that were asked
        patch = mock.patch.dict(suite_all.ASKED_FOR, {
            file: self.made_of for file in suite_all.ASKED_FOR})
        patch.start()
        self.addCleanup(patch.stop)

    def made_of(self, words):
        """What suite.py and connections.py make of their words, for a folder that was begun."""
        name = os.path.basename(words[0])

        def check_folder():
            self.folders.append((name, len(self.ran)))
            if name in self.refused:
                raise suite.Cannot('%s was begun with other programs' % words[0])
        return mock.Mock(check_folder=check_folder)

    def test_a_folder_of_other_programs_is_refused_before_the_first_step(self):
        self.go()
        self.assertEqual(self.folders, [])  # there was none
        steps = 'build,contract,connections,measure'
        for name in ('connections', 'measure'):
            write(os.path.join(self.folder, name, 'settings.json'))
            self.refused, self.folders = [name], []
            with self.assertRaisesRegex(suite_all.Stopped, name + ' was begun with other') as why:
                self.go('--only', 'connections,measure')
            self.assertEqual((why.exception.status, self.ran), (2, []))
        self.assertEqual(self.folders, [('connections', 0), ('measure', 0)])
        self.go('--only', 'build,contract')  # it is of a step that nobody wants
        self.stale = {'tokio'}
        with self.assertRaisesRegex(suite_all.Stopped, 'measure was begun with other'):
            self.go('--only', steps)
        self.assertEqual(len(self.ran), 1)  # the build, before which nobody can know

    def test_a_measurement_whose_settings_are_yet_to_be_found_is_not_refused(self):
        write(os.path.join(self.folder, 'measure/suite.json'))
        self.refused = ['measure']
        self.go('--only', 'connections,measure')
        self.assertEqual(self.folders, [])
        with self.assertRaises(suite_all.Stopped):
            self.go('--only', 'measure')

    def why(self, name):
        return name + ' is old' if name in self.stale else ''

    def go(self, *words):
        """What it says; self.ran gets the programs that it ran."""
        self.ran = []

        def run(command, seen=None):
            self.ran.append(command[1:] if command[1] != '-u' else command[2:])
            if 'build' in command[1] or 'check.py' in command[1]:
                self.stale.discard(self.builds(command))
            name, folder = os.path.basename(self.ran[-1][0]), self.ran[-1][1]
            start = os.path.join(folder, 'vtr --connections 4, start 1.json'
                                 if name == 'connections.py' else 'me/vtr-01.json')
            if seen:
                self.assertFalse(seen())
                write(os.path.join(folder, 'rates-vtr.json'))  # this is no start
                self.assertFalse(seen())
                if self.makes:
                    write(start)
                    self.assertTrue(seen())
                return self.after_ctrl_c
            if name == 'suite_contract.py':
                os.makedirs(folder, exist_ok=True)
            if '--try' in command and os.path.exists(start) and not self.keeps:
                os.utime(start, (1, 1))
            return self.status.get(name, 0)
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
        contract, trial, check, connections, measure = self.ran
        self.assertEqual(contract[2:], ['--servers', 'vtr,tokio,aspnet', '--division', '1/1/1'])
        self.assertEqual(trial[4:], ['--try', '--rows', 'all', '--division', '1/1/1'])
        self.assertEqual(check[2:], ['--servers', 'vtr,tokio,aspnet'])
        self.assertEqual(connections[4:], ['--division', '1/1/1'])
        self.assertEqual(measure[1:], [
            os.path.join(self.folder, 'measure-h2-me-db'), '--servers', 'vtr,tokio,aspnet',
            '--division', '1/1/1', '--starts', '5', '--contract', contract[1], '--ways', 'h2',
            '--rows', 'me,db'])
        self.assertIn('The page is %s/measure-h2-me-db/page.txt.' % self.folder, said)

    def test_the_baseline_is_by_all_five_ways(self):
        self.go('--only', 'measure')
        self.assertIn('http1,https,h2c,h2,h3', self.ran[-1])
        self.assertEqual(self.ran[-1][1], os.path.join(self.folder, 'measure'))

    def test_one_way_a_night_uses_what_the_first_steps_found(self):
        self.go('--ways', 'h2')
        self.assertEqual(self.names(), ALL)
        self.go('--ways', 'h3')
        self.assertEqual(self.names(), ALL[3:])  # connections.py goes on in its own folder
        self.assertEqual(self.ran[-1][1], os.path.join(self.folder, 'measure-h3'))

    def test_a_try_goes_through_all_steps_in_folders_of_its_own(self):
        found = os.path.join(self.folder, 'try-connections/settings.json')
        for words, rows, its, alone, ran in (
                (['--try'], 'me,db,connections', 'try-measure', 'h2-me', TRIED),
                # The settings are there by now, so there is no search to end in the middle.
                (['--try', '--rows', 'buy'], 'buy', 'try-measure-buy', 'h2-buy',
                 TRIED[:3] + TRIED[4:]),
                (['--try', '--rows', 'many', '--ways', 'https,http1'], 'many',  # it has no HTTPS
                 'try-measure-https-http1-many', 'http1-many', TRIED[:3] + TRIED[4:]),
                (['--try', '--rows', 'all', '--ways', 'h2c,h3'], 'all',
                 'try-measure-h2c-h3-all', 'h2c-me', TRIED[:3] + TRIED[4:])):
            said = self.go(*words)
            self.assertEqual(self.names(), ran)
            contract, trial, check = self.ran[:3]
            connections, measure, broken, on = self.ran[-4:]
            self.assertEqual(trial[5:7], ['--rows', rows])
            self.assertEqual(check[4:], ['--rows', rows] if rows != 'all' else [])
            self.assertEqual((connections[1], connections[-1]),
                             (os.path.join(self.folder, 'try-connections'), '--try'))
            self.assertEqual(measure[1], os.path.join(self.folder, its))
            self.assertIn('--try', measure)
            self.assertNotIn('--contract', measure)  # its settings mean nothing
            self.assertIn('The page is %s/%s/page.txt.' % (self.folder, its), said)
            # One way and one row, with what the contract says of the settings that were found.
            self.assertEqual(broken, on)
            way, row = alone.split('-')
            settings = ['--settings', found] if os.path.exists(found) else []
            self.assertEqual(on[1:], [
                os.path.join(self.folder, 'try-alone-' + alone), '--servers', 'vtr,tokio,aspnet',
                '--division', '1/1/1', '--try', '--starts', '6', '--contract', contract[1],
                '--ways', way, '--rows', row, *settings])
            write(found)
            if rows != 'all':  # what was tried with some rows is no trial of all
                self.go('--only', 'trial')
                self.assertEqual(self.names(), ['suite.py'])
                os.remove(self.ran[0][1] + '.passed')
        self.go()
        self.assertEqual(self.names(), ALL[3:])

    def test_what_does_not_end_or_go_on_after_ctrl_c_ends_a_try(self):
        self.go('--try', '--only', 'contract,trial,check')
        for status, self.makes in ((0, False), (130, False), (0, True), (1, True), (-2, True)):
            self.after_ctrl_c = status
            with self.assertRaisesRegex(suite_all.Stopped, 'and ended with %d' % status) as why:
                self.go('--try', '--only', 'connections')
            self.assertTrue(why.exception.status)
            self.assertEqual(self.names(), ['connections.py'])
            self.assertIn('after Ctrl', str(why.exception))
            if self.makes:
                os.remove(os.path.join(self.ran[0][1], 'vtr --connections 4, start 1.json'))
        self.after_ctrl_c, self.makes = 2, False  # it refused, and Ctrl+C had no part in it
        with self.assertRaisesRegex(suite_all.Stopped, 'ended with 2. What it says is') as why:
            self.go('--try', '--only', 'connections')
        self.assertEqual(why.exception.status, 2)
        self.makes = True
        self.after_ctrl_c, self.keeps = 130, False
        with self.assertRaisesRegex(suite_all.Stopped, 'did not keep what it had: .*start 1.json'):
            self.go('--try', '--only', 'connections')

    def test_the_contract_is_asked_again_when_its_cases_are_others(self):
        self.go('--only', 'contract')
        self.go('--only', 'contract')
        self.assertEqual(self.ran, [])
        folder = self.folder
        suite_all.suite.digest = lambda name: name + str(name.endswith('conformance.py'))
        self.go('--only', 'contract')
        self.assertEqual(self.names(), ['suite_contract.py'])
        self.assertTrue(self.ran[0][1].startswith(folder + '/contract-'))

    def test_the_measurement_has_the_settings_that_were_found(self):
        os.makedirs(os.path.join(self.folder, 'connections'))
        found = os.path.join(self.folder, 'connections/settings.json')
        with open(found, 'w', encoding='utf-8'):
            pass
        self.go('--only', 'measure')
        self.assertEqual(self.ran[0][-2:], ['--settings', found])

    def test_a_step_is_left_out_by_a_word(self):
        self.go('--without', 'contract,trial,connections')
        self.assertEqual(self.names(), ['suite_check.py', 'suite.py'])
        self.assertNotIn('--contract', self.ran[-1])
        self.go('--only', 'connections')
        self.assertEqual(self.names(), ['connections.py'])
        self.assertNotIn('The page is', self.go('--only', 'build'))
        self.assertEqual(self.ran, [])

    def test_nothing_comes_after_a_step_that_failed(self):
        for name, ran in (('suite_contract.py', ALL[:1]), ('suite.py', ALL[:2]),
                          ('suite_check.py', ALL[1:3]), ('connections.py', ALL[2:4])):
            self.status = {name: 1}
            with self.assertRaisesRegex(suite_all.Stopped, 'ended with 1.*--without') as why:
                self.go()
            self.assertEqual(why.exception.status, 1)
            # What passed before is not made again, and what failed is.
            self.assertEqual(self.names(), ran)
        self.status = {}
        self.go()
        self.assertEqual(self.names(), ALL[3:])

    def test_a_program_that_was_built_anew_is_tried_anew(self):
        steps = 'contract,trial,check'
        self.go('--only', steps)
        before = [command[1] for command in self.ran]
        self.assertEqual(self.go('--only', steps).count('It passed with these programs'), 3)
        self.assertEqual(self.ran, [])
        self.digests = 'two'
        self.go('--only', steps)
        self.assertEqual(self.names(), ALL[:3])
        self.assertFalse(set(before) & {command[1] for command in self.ran})

    def test_what_is_old_is_built_and_nothing_else(self):
        self.stale = {'load', 'tokio-techempower'}
        self.go('--only', 'build')
        root = suite.ROOT + '/'
        self.assertEqual([[word.removeprefix(root) for word in command] for command in self.ran], [
            ['tools/check.py', 'build', '-p', 'linux-clang-shipped', 'load'],
            ['benchmarks/suite/servers/build.py', 'tokio-techempower']])
        self.assertIn('Nothing was to be built', self.go('--only', 'build'))

    def test_without_a_curl_for_http3_it_says_so_once_and_goes_on(self):
        told = 'not run: no curl that speaks HTTP/3'
        for can, ways, count in ((False, 'http1,h3', 1), (False, 'http1', 0), (True, 'h3', 0)):
            with mock.patch.object(suite.conformance.asking, 'can', lambda way, can=can: can):
                said = self.go('--ways', ways, '--starts', '1', '--without', 'trial')
            self.assertEqual(said.count(told), count, ways)
            self.assertEqual(self.names()[-1], 'suite.py')

    def test_what_is_missing_ends_it_before_a_build_with_the_place_that_has_more(self):
        self.stale = {'tokio'}
        suite_all.missing = lambda *_: ['one', 'two']
        with self.assertRaises(suite_all.Stopped) as why:
            self.go()
        self.assertEqual((why.exception.status, str(why.exception)), (
            2, 'this is missing:\n  one\n  two\n  See ' + suite_all.INSTALLS))
        self.assertEqual(self.ran, [])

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
        self.lacks, self.no_sdk = {}, ''
        for where, name, new in (
                (suite.database, 'folder', lambda: self.bench),
                (suite_all, 'ROOT', self.bench),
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

    def told(self, *stale, servers=('vtr', 'tokio', 'aspnet')):
        todo = [(its, 'old') for _, its in suite_all.programs_for(servers) if its.name in stale]
        return suite_all.missing(list(servers), todo)

    def test_nothing_is_missing_where_all_is_there(self):
        self.assertEqual(self.told('tokio', 'aspnet'), [])

    def test_what_the_suites_own_folder_lacks_is_not_looked_for_in_the_system(self):
        for file, stale, says in (
                ('debs/usr/bin/memcached', (), 'the databases: memcached'),
                ('cargo/bin/cargo', ('tokio-techempower',), "Tokio's server: Rust 1.101.0"),
                ('debs/usr/lib/x86_64-linux-gnu/libmsquic.so.2', ('aspnet-techempower',),
                 "ASP.NET Core's server by HTTP/3: MsQuic (libmsquic.so.2)"),
                (self.quic[1], (), "ASP.NET Core's server by HTTP/3: MsQuic (libmsquic.so.2)")):
            path = os.path.join(self.bench, file)
            os.rename(path, path + '.away')
            (line,) = self.told(*stale)
            self.assertEqual(line, '%s is not there: nothing of the system is taken while %s/debs '
                                   'is there' % (says, self.bench))
            os.rename(path + '.away', path)
        os.remove(os.path.join(self.bench, 'cargo/bin/cargo'))
        self.assertEqual(self.told(), [])  # Tokio's server is built, so nobody needs Rust

    def test_what_the_system_lacks_is_named_with_its_package(self):
        shutil.rmtree(os.path.join(self.bench, 'debs'))
        system = made_up_system(self)
        self.assertEqual(self.told('tokio', 'aspnet'), [])
        for file, stale, says in (
                ('usr/lib/postgresql/16/bin/postgres', (),
                 'the databases: PostgreSQL 16 or newer is not there: '
                 'sudo apt install postgresql-16'),
                ('usr/bin/memcached', (),
                 'the databases: memcached is not there: sudo apt install memcached'),
                ('bin/rustup', ('tokio',),
                 "Tokio's server: Rust 1.101.0 is not there: "
                 'sudo apt install rustup && rustup toolchain install 1.101.0'),
                ('lib/libmsquic.so.2', ('aspnet',),
                 "ASP.NET Core's server by HTTP/3: MsQuic (libmsquic.so.2) is not there: "
                 "sudo apt install libmsquic, from Microsoft's own package source")):
            path = os.path.join(system, file)
            os.rename(path, path + '.away')
            self.assertEqual(self.told(*stale), [says])
            os.rename(path + '.away', path)
        # A shop that was built here takes the system's too, and one from elsewhere brings its own.
        os.remove(os.path.join(self.bench, self.quic[0]))
        self.assertEqual(self.told(), [])
        os.remove(os.path.join(system, 'lib/libmsquic.so.2'))
        self.assertEqual(len(self.told()), 1)
        self.assertEqual(self.told(servers=['vtr', 'tokio']), [])

    def test_a_library_of_the_system_that_is_not_there_is_named(self):
        self.lacks = {'postgres': ['libicuuc.so.74', 'libnuma.so.1']}
        (line,) = self.told()
        self.assertIn('postgres needs libicuuc.so.74, libnuma.so.1, which is not there', line)

    def test_a_shop_on_dotnet_without_an_sdk_is_told_with_its_package(self):
        self.no_sdk = 'it takes a newer SDK'
        for name in ('aspnet', 'aspnet-techempower'):
            self.assertEqual(self.told(name),
                             ['it takes a newer SDK: sudo apt install dotnet-sdk-10.0'])
        self.assertEqual(self.told(), [])  # both are there, so nobody needs an SDK
        self.no_sdk = ''
        self.assertEqual(self.told('aspnet'), [])

    def test_the_brief_has_the_place_that_the_messages_name(self):
        file, heading = suite_all.INSTALLS.split(', ')
        with open(os.path.join(suite.ROOT, file), encoding='utf-8') as f:
            self.assertIn('\n## %s\n' % heading.strip('"'), f.read())


class InstalledTest(unittest.TestCase):
    """installed.py and database.py over a system that is made up, and beside it a folder of the
    suite's own."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.bench = temporary.name
        self.addCleanup(setattr, suite.database, 'folder', suite.database.folder)
        suite.database.folder = lambda: self.bench
        self.system = made_up_system(self)

    def its(self):
        return installed.Installed(self.bench)

    def test_the_databases_are_the_systems_with_the_data_in_the_suites_folder(self):
        its = suite.database.Databases()
        self.assertEqual(its.programs, self.system + '/usr/lib/postgresql/16/bin')
        self.assertEqual(its.its.share, self.system + '/usr/share/postgresql/16')
        self.assertEqual(its.its.memcached, self.system + '/usr/bin/memcached')
        self.assertEqual(its.environment()['LD_LIBRARY_PATH'], os.environ['LD_LIBRARY_PATH'])
        self.assertEqual(os.path.dirname(its.cluster), self.bench)
        self.assertTrue(its.cluster.endswith(its.made_from))

    def test_the_suites_own_folder_comes_first(self):
        for file in ('usr/lib/postgresql/16/bin/postgres', 'usr/bin/memcached'):
            write(os.path.join(self.bench, 'debs', file))
        its = suite.database.Databases()
        self.assertEqual(its.programs, self.bench + '/debs/usr/lib/postgresql/16/bin')
        self.assertEqual(its.its.share, self.bench + '/debs/usr/share/postgresql/16')
        self.assertEqual(its.environment()['LD_LIBRARY_PATH'],
                         self.bench + '/debs/usr/lib/x86_64-linux-gnu')
        self.assertEqual((its.its.cargo()[0], its.its.quic()), ([], None))
        write(self.bench + '/cargo/bin/cargo')
        self.assertEqual(its.its.cargo(), (
            [self.bench + '/cargo/bin/cargo', '+1.101.0'],
            {'RUSTUP_HOME': self.bench + '/rustup', 'CARGO_HOME': self.bench + '/cargo'}))

    def test_the_newest_postgresql_with_a_server_is_taken(self):
        write(self.system + '/usr/lib/postgresql/9/bin/postgres')
        write(self.system + '/usr/lib/postgresql/15/bin/postgres')
        write(self.system + '/usr/lib/postgresql/18/bin/psql')  # the client alone
        self.assertEqual(self.its().version, 16)
        write(self.system + '/usr/lib/postgresql/17/bin/postgres')
        its = suite.database.Databases()
        self.assertEqual(its.its.share, self.system + '/usr/share/postgresql/17')
        # What 16 made is not for it.
        self.assertTrue(its.cluster.endswith(its.made_from + '-17'))
        for name in ('16', '17'):
            shutil.rmtree(self.system + '/usr/lib/postgresql/' + name)
        with self.assertRaisesRegex(suite.database.Missing, 'PostgreSQL 16 or newer is not there'):
            suite.database.Databases()

    def test_rust_is_rustups_and_of_the_one_version(self):
        self.assertEqual(self.its().cargo(), ([self.system + '/bin/cargo', '+1.101.0'], {}))
        for listed in ('1.101.01-x86_64-unknown-linux-gnu', 'stable-x86_64-unknown-linux-gnu',
                       'no installed toolchains'):
            write(self.system + '/bin/rustup', '#!/bin/sh\necho "%s"\n' % listed)
            self.assertEqual(self.its().cargo(), ([], {}), listed)

    def test_msquic_is_the_file_that_the_loader_takes(self):
        quic = self.its().quic()
        self.assertEqual(quic, self.system + '/lib/libmsquic.so.2.6.5')
        self.assertEqual(installed.quic_version(quic), '2.6.5')
        self.assertEqual(installed.quic_version(self.system + '/lib/libmsquic.so.2'), '2.6.5')
        os.remove(self.system + '/lib/libmsquic.so.2.6.5')
        self.assertIsNone(self.its().quic())

    def test_a_check_beside_others_takes_the_same_programs(self):
        own = suite_check.bench_of('vtr')
        self.assertEqual(installed.Installed(own).postgres, self.its().postgres)
        write(self.bench + '/debs/usr/bin/memcached')
        own = suite_check.bench_of('vtr')
        self.assertEqual(installed.Installed(own).memcached, own + '/debs/usr/bin/memcached')


class ProgramTest(unittest.TestCase):
    """The real run_it() and lacking()."""

    def test_libraries_that_are_not_there_are_seen(self):
        self.assertEqual(suite_all.lacking(sys.executable, {}), [])
        with tempfile.TemporaryDirectory() as folder:
            ldd = os.path.join(folder, 'ldd')
            with open(ldd, 'w', encoding='utf-8') as f:
                f.write('#!/bin/sh\necho "\tlibone.so => not found"\necho "\tlibc.so.6 => /x"\n')
            os.chmod(ldd, stat.S_IRWXU)
            path = os.environ['PATH']
            self.addCleanup(os.environ.__setitem__, 'PATH', path)
            os.environ['PATH'] = folder + ':' + path
            self.assertEqual(suite_all.lacking('any', {}), ['libone.so'])

    def test_a_program_gets_ctrl_c_when_it_is_time(self):
        with tempfile.TemporaryDirectory() as folder:
            start = os.path.join(folder, 'start')
            code = ('import sys, time\n'
                    'try:\n'
                    '    open(%r, "w").close()\n'
                    '    time.sleep(15)\n'
                    'except KeyboardInterrupt:\n'
                    '    sys.exit(130)\n' % start)
            began = time.monotonic()
            self.assertEqual(suite_all.run_it([sys.executable, '-c', code],
                                              lambda: os.path.exists(start)), 130)
            self.assertLess(time.monotonic() - began, 10)
            # One that ends before it is time keeps its own status.
            self.assertEqual(suite_all.run_it([sys.executable, '-c', 'raise SystemExit(4)'],
                                              lambda: False), 4)
            os.remove(start)
            deaf = code.replace('sys.exit(130)', 'time.sleep(15)')
            with (mock.patch.object(suite_all, 'ENDS_IN', 0.5),
                  self.assertRaisesRegex(suite_all.Stopped, 'did not end within')):
                suite_all.run_it([sys.executable, '-c', deaf], lambda: os.path.exists(start))
            self.assertLess(time.monotonic() - began, 14)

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
