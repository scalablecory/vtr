"""tools/own_tests.py, which says whose a test is, and what `check.py gate` makes of it: it runs
every test of a component, scripts and checks that something does not compile among them, or names
each that it left out with the reason. ctest's listing and the presets are fixtures."""
import argparse
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check  # noqa: E402
import gate  # noqa: E402
import gate_fakes  # noqa: E402
import gate_progress  # noqa: E402
import own_tests  # noqa: E402

gate.deps_passed.passed = lambda root: None  # not what ran in this checkout

KNOWN = {'web': 'libraries/net/web', 'web-app': 'examples/web-app', 'http': 'libraries/net/http',
         'site': 'examples/site'}
DIRS = {'router_test': 'libraries/net/web', 'late_test': 'libraries/net/web/tests',
        'web_app_boots': 'examples/web-app', 'web_in_http': 'libraries/net/http',
        'webs_test': '.', 'web_match_qemu': '.', 'web_app_image': 'tests/hello', 'web': '.'}


class Whose(unittest.TestCase):
    def own(self, name):
        return own_tests.of(DIRS, name, KNOWN[name], KNOWN)

    def test_those_of_its_directory_and_those_of_nobody_s_with_its_name(self):
        self.assertEqual(self.own('web'), {'router_test', 'late_test', 'web_match_qemu', 'web'})

    def test_the_longer_name_has_a_test_that_fits_two(self):
        self.assertEqual(self.own('web-app'), {'web_app_boots', 'web_app_image'})

    def test_a_test_that_another_component_adds_is_that_one_s(self):
        self.assertEqual(self.own('http'), {'web_in_http'})

    def test_elsewhere_names_each_test_once_with_the_first_preset_that_has_it(self):
        tests = {'gcc': {'a': 'examples/site'},
                 'kvm': {'a': 'examples/site', 'b': 'examples/site', 'x': 'examples/other'},
                 'arm': {'b': 'examples/site', 'c': 'examples/site'}}
        self.assertEqual(own_tests.elsewhere('site', 'examples/site', ['gcc'], ['kvm', 'arm'],
                                             KNOWN, tests.get), [('kvm', ['b']), ('arm', ['c'])])

    def test_the_components_of_this_tree(self):
        found = own_tests.components(check.ROOT)
        self.assertEqual((found['web'], found['wasm'], found['website']),
                         ('libraries/net/web', 'hal/wasm', 'examples/website'))


BUILD = check.ROOT + '/build/p/'


def listed(name, command, *labels):
    return {'name': name, 'command': command,
            'properties': [{'name': 'LABELS', 'value': list(labels)}]}


PYTHON = '/usr/bin/python3'
SITE = [listed('site_runs', [BUILD + 'vtr/site/site']),
        listed('site_script', [PYTHON, 'x.py'], 'build-nothing'),
        listed('site_refused', ['/usr/bin/g++-14', 'x.cpp'], 'build-target:site'),
        listed('site_page', [PYTHON, '/r/tools/browser/run_page.py', '--mount', '/',
                             BUILD + 'vtr/site/out/site'], 'build-target:site_files'),
        listed('site_unlabelled', [PYTHON, 'y.py']),
        listed('site_at_the_root', [BUILD + 'site_at_the_root']),
        listed('other_runs_it', [PYTHON, 'z.py', BUILD + 'vtr/site/site'], 'build-target:site',
               'build-target:other'),
        listed('other_test', [BUILD + 'vtr/other/other_test'])]
PLACES = {**{t['name']: 'examples/site' for t in SITE if t['name'].startswith('site')},
          'site_at_the_root': '.', 'other_runs_it': 'examples/other',
          'other_test': 'examples/other'}


class Gate(gate_fakes.Alone):
    """The gate of the application `site`, with the listing SITE."""

    def patched(self, tests, browser='edge', failed=0):
        self.built, self.ran = [], None

        def run(cmd, log, **_):
            if cmd[0] != 'ctest':
                return 0, '', 0.0
            self.ran = cmd[cmd.index('-R') + 1][2:-2].split('|')
            lines = ['1/9 Test #%d: %s ...   Passed   2.50 sec\n' % (i, t)
                     for i, t in enumerate(self.ran)]
            return failed, ''.join(lines) + '100% tests passed, 0 tests failed out of 9\n', 1.0
        stack = contextlib.ExitStack()
        for one in (
                patch.object(check, 'ensure_configured', return_value=True),
                patch.object(check, 'component_dir', side_effect=KNOWN.get),
                patch.object(check, 'cmd_lint', return_value=0),
                patch.object(check, 'hosted_components', return_value=['site']),
                patch.object(check.cmake_tests, 'test_dirs', return_value=PLACES),
                patch.object(check.own_tests, 'components', return_value=KNOWN),
                patch.object(check.subprocess, 'run', return_value=subprocess.CompletedProcess(
                    [], 0, json.dumps({'tests': tests}), '')),
                patch.object(check, 'run', side_effect=run),
                patch.object(check, 'build', side_effect=lambda p, t: self.built.append(t) or True),
                patch.object(gate, 'gate_script', return_value=True),
                patch.object(gate, 'changed_since_main', return_value=set()),
                patch.object(gate, 'testing_presets', side_effect=lambda cdir, usual: 'p'),
                patch.object(gate.browser, 'find', return_value=browser)):
            stack.enter_context(one)
        return stack

    def gate(self, tests=SITE, presets=None, name='site', **how):
        args = argparse.Namespace(component=name, presets=presets, base='main', no_fix=True)
        out = io.StringIO()
        with self.patched(tests, **how), contextlib.redirect_stdout(out):
            status = gate.cmd_gate(args)
        return status, out.getvalue()

    def test_every_test_of_the_component_runs_and_what_its_labels_name_is_built(self):
        status, out = self.gate()
        self.assertEqual(status, 0, out)
        self.assertEqual(self.ran, ['site_runs', 'site_script', 'site_refused', 'site_page',
                                    'site_at_the_root', 'other_runs_it'])
        # The folder that a page is served from is no target, though the command names it.
        self.assertEqual(self.built, [['other', 'site', 'site_at_the_root', 'site_files']])

    def test_one_that_does_not_say_what_it_needs_is_named_with_the_reason(self):
        out = self.gate()[1]
        self.assertIn('[skip] tests p site: 1 without a label that says what to build', out)
        self.assertIn('gate site: 1 of its tests did not run:\n    1 not run (on p, without a '
                      'label', out)
        self.assertIn('"ctest labels")): site_unlabelled\n', out)
        self.assertTrue(out.endswith('; 1 of its tests did not run, named above\n'), out)

    def test_page_tests_are_named_and_no_failure_without_a_browser(self):
        status, out = self.gate(browser=None)
        self.assertEqual(status, 0, out)
        self.assertNotIn('site_page', self.ran)
        self.assertIn('    1 not run (on p, page tests: no headless browser is on this '
                      'machine): site_page\n', out)
        self.assertTrue(out.endswith('; 2 of its tests did not run, named above\n'), out)

    def test_page_tests_alone_run_nothing_and_say_so(self):
        status, out = self.gate([SITE[3]], browser=None)
        self.assertEqual((status, self.ran, self.built), (0, None, []), out)
        self.assertTrue(out.endswith('; 1 of its tests did not run, named above\n'), out)

    def test_tests_that_need_no_target_build_nothing(self):
        # A build without a target would be one of the whole tree.
        status, out = self.gate([SITE[1]])
        self.assertEqual((status, self.ran, self.built), (0, ['site_script'], []), out)
        self.assertTrue(out.endswith('"What implemented means")\n'), out)
        self.assertNotIn('did not run', out)

    def test_a_component_without_a_test_fails(self):
        with patch.object(check, 'configure', return_value=True):
            status, out = self.gate([SITE[-1]])
        self.assertEqual(status, 1)
        self.assertIn('[FAIL] gate p site: it has no test there', out)

    def test_the_time_of_what_runs_no_program_of_it_is_told(self):
        self.assertIn('    3 of them run no program of site (scripts, checks that something does '
                      'not compile): 7.5 s, one after another\n', self.gate()[1])
        self.assertNotIn('run no program', self.gate(SITE[:1])[1])

    def test_a_program_of_the_root_that_is_not_built_yet_is_found(self):
        test = dict(SITE[5], command=None)
        with patch.object(check, 'ctest_file_commands',
                          return_value={'site_at_the_root': [BUILD + 'site_at_the_root']}):
            status, out = self.gate([SITE[0], test])
        self.assertEqual((status, self.ran), (0, ['site_runs', 'site_at_the_root']), out)

    def test_tests_of_other_presets_are_named_but_not_when_presets_are_given(self):
        self.elsewhere.return_value = [('kvm', ['site_boots', 'site_boots_tls'])]
        status, out = self.gate(SITE[:1])
        self.assertEqual(status, 0)
        self.assertIn('gate site: 2 of its tests did not run:\n    2 not run (only kvm has them: '
                      'tools/check.py gate site --presets kvm --only tests): site_boots, '
                      'site_boots_tls\n', out)
        self.assertEqual(self.elsewhere.call_args.args, ('site', 'examples/site', ['p']))
        self.assertNotIn('did not run', self.gate(SITE[:1], presets='p')[1])
        self.assertIn('site_unlabelled', self.gate(presets='p')[1].split('did not run:')[1])

    def test_each_of_several_components_says_what_it_lacks(self):
        self.elsewhere.side_effect = lambda n, *_: [('kvm', ['x'])] if n == 'site' else []
        with patch.object(gate, 'gate_component', return_value=True):
            out = self.gate(name='site,web')[1]
        self.assertIn('gate site: its steps passed; 1 of its tests did not run, named above\n', out)
        self.assertIn('gate web: its steps passed\n', out)

    def test_presets_that_cannot_be_read_are_said(self):
        self.elsewhere.side_effect = ValueError('no such file')
        self.assertIn('[note] site: which tests other presets have is not known: no such file',
                      self.gate(SITE[:1])[1])


class Counted(unittest.TestCase):
    """gate_progress.Progress: what ran on one preset did run."""

    def test_a_test_that_ran_on_one_preset_is_not_missing(self):
        progress = gate_progress.Progress()
        interop = 'interop-runner cases: they run on linux-gcc alone'
        progress.tested('quic', 'linux-gcc', ['a', 'b'], {})
        progress.tested('quic', 'linux-clang', ['a'], {'b': interop, 'c': 'no reason'})
        self.assertEqual(progress.missing('quic'), (
            1, ['    1 not run (on linux-clang, no reason): c']))

    def test_the_reason_told_is_the_preset_s_that_could_run_it(self):
        progress = gate_progress.Progress()
        progress.tested('quic', 'linux-clang', [], {'b': 'interop-runner cases: gcc alone'})
        progress.tested('quic', 'linux-gcc', [], {'b': 'interop-runner cases: no change'})
        self.assertEqual(progress.missing('quic')[1], [
            '    1 not run (on linux-gcc, interop-runner cases: no change): b'])

    def test_a_pass_without_the_page_tests_stands_for_nothing_later(self):
        progress = gate_progress.Progress()
        progress.tested('a', 'p', ['t'], {'b': 'interop-runner cases: no change'})
        self.assertTrue(progress.complete('a', 'p'))
        progress.tested('a', 'q', ['t'], {'c': 'page tests: no browser'})
        self.assertTrue(progress.complete('a', 'p'))
        self.assertFalse(progress.complete('a', 'q'))


if __name__ == '__main__':
    unittest.main()
