#!/usr/bin/env python3
"""Tests of check_site.py: its list against the workflow that publishes the site and against the
tests that there are, how it runs them, and what it says at a run that failed. Mutations:
mutations.json."""
import contextlib
import importlib.util
import io
import os
import re
import tempfile
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
spec = importlib.util.spec_from_file_location('check_site', HERE.parent / 'check_site.py')
check_site = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_site)

WORKFLOW = (ROOT / '.github/workflows/website.yml').read_text(encoding='utf-8')
# A test that this one says nothing of, and why.
ELSEWHERE = {
    'website_routes_test': 'builds the whole of hello-web, and reads no page: the gate runs it',
    'website_curves_tool_test': 'tries a tool for whoever changes the drawing, and no page'}


class OneList(unittest.TestCase):
    def test_the_workflow_runs_each_step_of_the_list_once_in_its_order(self):
        said = re.findall(r'run: .*check_site\.py(.*)', WORKFLOW)
        self.assertEqual(said, [' ' + step for step in check_site.STEPS] + [' failed'])
        # and no test beside the list
        self.assertNotIn('check.py test', WORKFLOW)

    def test_no_step_waits_for_another_and_the_untried_ones_stop_nothing(self):
        for step in check_site.STEPS:
            own = re.search(r'check_site\.py %s\n((?: {8}.*\n)*)' % step, WORKFLOW)[1]
            on = 'ready' if step == 'tree' else 'site'
            self.assertIn("if: ${{ !cancelled() && steps.%s.outcome == 'success' }}" % on, own)
            self.assertEqual('continue-on-error: true' in own, step in check_site.UNTRIED, step)

    def test_every_test_of_a_page_is_in_the_list(self):
        there = set()
        for folder, prefix in (('website', 'website_'), ('theme-studio', 'theme_studio_'),
                               ('contour-wav', 'contour_')):
            text = (ROOT / 'examples' / folder / 'CMakeLists.txt').read_text(encoding='utf-8')
            there |= set(re.findall(r'vtr_browser_test\(NAME (\w+)', text))
            if folder == 'website':
                pages = re.search(r'foreach\(page ([^)]*)\)', text)[1].split()
                there |= {prefix + page for page in pages}
                there |= set(re.findall(r'add_test\(\s*NAME (\w+)', text))
        listed = {name for _, _, names in check_site.STEPS.values() for name in names}
        self.assertEqual(there - listed, set(ELSEWHERE))
        self.assertLessEqual({name for name in listed if name.endswith('_page_test')}, there)


class Run(unittest.TestCase):
    def test_each_preset_runs_its_tests_together_and_one_that_fails_stops_no_other(self):
        for fails in (None, 'linux-clang', 'wasm'):
            calls = []

            def call(argv, calls=calls, fails=fails):
                calls.append(argv)
                return int(fails in argv)
            with mock.patch.object(check_site, 'STEPS', {
                    'a': ('', 'linux-clang', ('x',)), 'b': ('', 'wasm', ('y',)),
                    'c': ('', 'wasm', ('z', 'website_calm_test'))}):
                self.assertEqual(check_site.run(['a', 'b', 'c'], 3, True, call), fails is None)
            self.assertEqual([argv[3:] for argv in calls], [
                ['x', '-p', 'linux-clang', '-j', '3'],
                ['y,y_runner,z,website_calm_test,z_runner', '-p', 'wasm', '-j', '3']])

    def test_the_audit_builds_the_site_and_looks_at_it_when_it_is_built(self):
        for builds, looks, asked in ((0, 0, 2), (0, 1, 2), (1, 0, 1)):
            answers = [builds, looks]
            with mock.patch.object(check_site.subprocess, 'call') as unused:
                calls = mock.Mock(side_effect=answers)
                self.assertEqual(check_site.audit(3, calls), builds or looks)
                unused.assert_not_called()
            self.assertEqual(calls.call_count, asked)
        with mock.patch.object(check_site, 'audit', return_value=1) as audit:
            self.assertEqual(check_site.main(['audit', '-j', '2']), 1)
        audit.assert_called_once_with(2)

    def test_the_letters_of_the_runner_are_for_the_browser_of_windows(self):
        for found, expected in (('edge', True), ('/x/chrome-headless-shell', False)):
            with mock.patch.object(check_site.browser, 'find', lambda f=found: f), \
                    mock.patch.object(check_site, 'run', return_value=False) as run, \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(check_site.main(['hello']), 1)
            self.assertEqual(run.call_args.args, (['hello'], 6, expected))


CTEST = '''Test project {root}/build/wasm
test 17
      Start 17: website_first_test

17: Test command: /usr/bin/python3 "{root}/tools/browser/run_page.py"
17: Working Directory: {root}/build
17: Test timeout computed to be: 120
17: the page gives another text:
17: +100% wide: {root}/a, b\x1b[31m!\x1b[0m
1/1 Test #17: website_first_test ....***Failed

The following tests FAILED:
'''
NINJA = '''[1/3] Building CXX object a.o
FAILED: a.o
ccache base_dir={root} /usr/bin/clang++-20 -c a.cpp
a.cpp:1:1: error: no such thing
ninja: build stopped: subcommand failed.
'''


class Said(unittest.TestCase):
    def test_a_test_says_its_own_lines_once(self):
        self.assertEqual(check_site.said(CTEST.format(root=ROOT)),
                         ['the page gives another text:', '+100% wide: a, b!'])

    def test_a_build_says_its_errors_without_the_command(self):
        self.assertEqual(check_site.said(NINJA.format(root=ROOT)), [
            'FAILED: a.o', 'a.cpp:1:1: error: no such thing',
            'ninja: build stopped: subcommand failed.'])

    def test_a_long_text_has_its_beginning_and_its_end_and_no_home(self):
        lines = check_site.said('\n'.join(['%s/%d' % (Path.home(), i) + 'x' * 900
                                           for i in range(500)]))
        self.assertEqual(len(lines), check_site.MOST_LINES + 1)
        self.assertEqual([lines[0][:4], lines[30], lines[-1][:6]],
                         ['~/0x', '... 440 lines ...', '~/499x'])
        self.assertEqual({len(line) for line in lines if '...' not in line}, {400})

    def test_a_note_is_one_line_and_as_github_reads_it(self):
        self.assertEqual(check_site.note('a: b, c', ['50%', 'x\r', ': y']),
                         '::error title=a%3A b%2C c::50%25%0Ax%0D%0A: y')

    def test_ten_notes_at_most_and_the_newest_of_each(self):
        def logs(count):
            return [('wasm-test-t%02d.failed-20261226-1.log' % i, 'old') for i in range(count)]
        self.assertEqual(len(check_site.notes(logs(10))), 10)
        many = check_site.notes([('wasm-test-t00.failed-20261226-2.log', 'new'), *logs(12)])
        self.assertEqual(len(many), 10)
        self.assertEqual(many[0], '::error title=t00 failed::new')
        self.assertEqual(many[-1], '::error title=3 more failed::t09%0At10%0At11')
        self.assertEqual(check_site.notes([('wasm-build.failed-20261226-1.website.log', 'x')]),
                         ['::error title=wasm-build website failed::x'])

    def test_the_next_steps_learn_whether_anything_failed(self):
        with tempfile.TemporaryDirectory() as folder:
            os.makedirs(folder + '/build/logs')
            out = Path(folder, 'out')
            for expected in ('any=false\n', 'any=true\n'):
                out.write_text('', encoding='utf-8')
                with mock.patch.object(check_site, 'ROOT', Path(folder)), \
                        mock.patch.dict(os.environ, GITHUB_OUTPUT=str(out)), \
                        contextlib.redirect_stdout(io.StringIO()) as said:
                    self.assertEqual(check_site.main(['failed']), 0)
                self.assertEqual(out.read_text(encoding='utf-8'), expected)
                self.assertEqual('::error' in said.getvalue(), 'true' in expected)
                Path(folder, 'build/logs/wasm-test-a.failed-20261226-1.log').write_text(
                    'x', encoding='utf-8')


if __name__ == '__main__':
    unittest.main()
