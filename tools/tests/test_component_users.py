"""tools/component_users.py, `check.py list --users NAME`. The sources are a repository of the
test's own, and what the CMake files say is given as the interpreter would (test_preset_reach.py's
`preset`). Mutations: component_users_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import component_users  # noqa: E402
import listing  # noqa: E402
from test_preset_reach import preset  # noqa: E402

TREE = {
    'hal/big-bus/include/vtr/bus.hpp': '',
    'hal/big-bus/tests/own.cpp': '#include <vtr/bus.hpp>\n',
    'libraries/net/near/include/vtr/near.hpp': '#include <vtr/bus.hpp>\n',
    'libraries/net/near/tests/near.cpp': '#include <vtr/near.hpp>\n',
    'examples/app/sim.cpp': '#include <vtr/near.hpp>\n',
    'examples/app/other.cpp': '',
}
SOURCES = {'own': ['hal/big-bus/tests/own.cpp'], 'near': ['libraries/net/near/tests/near.cpp'],
           'sim': ['examples/app/sim.cpp'], 'other': ['examples/app/other.cpp'],
           'image': ['examples/app/sim.cpp']}
# {preset: {test: (the directory of its CMake file, the program it runs)}}
TESTS = {
    'linux-gcc': {'big_bus_test': ('hal/big-bus', 'own'), 'near_test': ('libraries/net/near',
                                                                        'near'),
                  'app_sim_loss': ('examples/app', 'sim'), 'app_sim': ('examples/app', 'sim'),
                  'app_sim_big_bus_host': ('examples/app', 'sim'), 'app_run': ('examples/app',
                                                                               'own2'),
                  'app_other': ('examples/app', 'other'), 'app_footprint': ('examples/app', 'sim')},
    'kvm-x86_64': {'app_sim': ('examples/app', 'sim'), 'app_qemu': ('examples/app', 'image')},
}


class Users(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = os.path.realpath(there.name)
        for path, text in TREE.items():
            Path(self.root, path).parent.mkdir(parents=True, exist_ok=True)
            Path(self.root, path).write_text(text)
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        self.tests, self.now = TESTS, None
        for one in (patch.object(component_users.cmake_tests, 'interpret', side_effect=self.read),
                    patch.object(component_users.cmake_tests, 'dirs_of', side_effect=lambda *_: {
                        t: d for t, (d, *_) in self.now.items()})):
            one.start()
            self.addCleanup(one.stop)

    def read(self, name, _):
        if name == 'windows-clang' and self.tests is TESTS:
            raise component_users.cmake_tests.Unsupported('x() is not known')
        self.now = self.tests.get(name, {})
        return preset(self.root, {**SOURCES, 'own2': SOURCES['sim']}, {},
                      {t: ([p, *(os.path.join(self.root, s) for s in scripts)], [])
                       for t, (_, p, *scripts) in self.now.items()})

    def show(self, name, directory):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = component_users.show(name, directory, self.root)
        return status, out.getvalue().splitlines(), err.getvalue()

    def test_commands_with_one_test_of_a_program_and_those_named_for_the_component(self):
        status, out, err = self.show('big-bus', 'hal/big-bus')
        self.assertEqual(out, [
            'tools/check.py test -p linux-gcc app_run,app_sim_big_bus_host  # of 4',
            'tools/check.py test -p kvm-x86_64 app_qemu',
            'tools/check.py test --dependents big-bus -p linux-gcc  # the tests of other '
            'libraries, none of them above'])
        self.assertEqual(status, 1)  # one preset could not be read
        self.assertIn('[INCOMPLETE] windows-clang: x() is not known', err)
        self.assertIn('one test of each program', err)

    def test_each_script_that_plays_the_component_s_peer_is_listed_too(self):
        """hello_web_now_linux counts the questions of dns, and only its script says so."""
        for path, text in (('late.py', 'class NearServer:\n    pass\n'), ('t.py', '# near\n')):
            Path(self.root, 'examples/app', path).write_text(text)
        app = 'examples/app'
        self.tests = {'linux-gcc': {
            'app_late': (app, 'sim', app + '/late.py'), 'app': (app, 'sim', app + '/t.py'),
            'app_other_script': (app, 'sim', app + '/t.py'),
            'app_without': (app, 'other', app + '/late.py')}}
        self.assertEqual(self.show('near', 'libraries/net/near')[1][0],
                         'tools/check.py test -p linux-gcc app,app_late  # of 3')

    def test_what_plays_a_peer(self):
        for name, line in (('dns', 'class DnsServer:'), ('dns', '    def start_dns(self):'),
                           ('dns', 'class LateDnsServer(Base):'),
                           ('dns-sd', 'def _dns_sd_reply():'), ('dns-sd', 'class DnsSdPeer:'),
                           ('mdns', 'def mdns_probes(x):')):
            self.assertTrue(component_users.plays_peer('import os\n' + line, name), line)
        for name, line in (('dns', 'def mdns_probes(x):'), ('dns', 'def test_dns_is_quiet(self):'),
                           ('dns', '# class DnsServer'), ('dns', 'SERVER = DnsServer()'),
                           ('ip', 'def ipv6_only():'), ('ip', 'def clip_it():')):
            self.assertFalse(component_users.plays_peer('import os\n' + line, name), line)

    def test_the_tests_to_run_are_one_preset_s_with_what_is_left(self):
        def users(preset, name='big-bus', directory='hal/big-bus'):
            with contextlib.redirect_stdout(io.StringIO()) as out:
                return component_users.users_tests(preset, name, directory, self.root), \
                    out.getvalue()
        tests, out = users('kvm-x86_64')  # app_sim too, which linux-gcc has as well
        self.assertEqual(tests, ['app_qemu', 'app_sim'])
        self.assertIn('[note] --users big-bus: 2 of the 2 tests of kvm-x86_64 that have it: ', out)
        self.assertIn('; tools/check.py list --users big-bus has those of the other presets', out)
        self.assertEqual(users('windows-clang'), (None, '[FAIL] --users: tools/cmake_tests.py '
                                                  'cannot read windows-clang: x() is not known\n'))
        tests, out = users('qemu-aarch64')
        self.assertEqual(tests, [])
        self.assertIn('[skip] --users: no composition on qemu-aarch64 has big-bus; ', out)

    def test_what_no_composition_has(self):
        self.tests = {'linux-gcc': {'app_other': ('examples/app', 'other')}}
        status, [command], err = self.show('near', 'libraries/net/near')
        self.assertEqual((status, err), (1, 'no composition has near\n'))
        self.assertIn('test --dependents near -p linux-gcc ', command)
        self.assertIn(' -p windows-clang ', self.show('near', 'hal/windows/near')[1][-1])

    def test_list_takes_a_component_by_its_name(self):
        args = argparse.Namespace(users='near', tests=None, substr=None, preset='linux-gcc')
        with patch.object(listing.check, 'component_dir', {'near': 'n/near'}.get), \
                patch.object(component_users, 'show', return_value=0) as show, \
                contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(listing.cmd_list(args), 0)
            show.assert_called_once_with('near', 'n/near', listing.check.ROOT)
            args.users = 'nera'
            self.assertEqual(listing.cmd_list(args), 2)

    def test_list_refuses_what_it_would_leave_out_in_silence(self):
        for given, why in (({'users': 'near', 'substr': 'x'}, 'beside it: x, --users near'),
                           ({'users': 'near', 'tests': 'y'}, '--tests y, --users near'),
                           ({'substr': 'x', 'preset': 'nosuch'}, "no preset 'nosuch'; there are")):
            args = argparse.Namespace(**{'users': None, 'tests': None, 'substr': None,
                                         'preset': 'linux-gcc', **given})
            with contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(listing.cmd_list(args), 2)
            self.assertIn(why, err.getvalue())


if __name__ == '__main__':
    unittest.main()
