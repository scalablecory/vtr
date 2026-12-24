"""Scope selection and evidence use fixture trees; external suites never execute."""
import ast
from collections import Counter
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from ci import scope  # noqa: E402


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


run = load('scoped_ci_run', ROOT / 'tools/ci/run.py')
wrapper = load('https_scope', ROOT / 'examples/https/validation_scope.py')


class ScopeTests(unittest.TestCase):
    def setUp(self):
        self.original = scope.CURRENT
        self.addCleanup(setattr, scope, 'CURRENT', self.original)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        for name, value in (('STATE', self.tmp.name), ('RUN', 'fixture-run')):
            patcher = patch.object(run, name, value)  # the stages run inside one tier run
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_cli(self):
        for mode in ('outer', 'last-line', 'status', 'ctest'):
            self.assertEqual(scope.configure([mode, '--scope', 'm5']), [mode])
            self.assertEqual(scope.CURRENT, 'm5')
        scope.configure(['outer'])
        self.assertEqual(scope.CURRENT, 'full')
        for args in (['--scope'], ['--scope', 'typo'],
                     ['--scope', 'm5', '--scope', 'full']):
            with self.assertRaises(SystemExit):
                scope.configure(args)

    def test_selection_substitutes_four_and_preserves_ordinary(self):
        full = ['https_tlsfuzzer_' + str(i) for i in (1, 2, 3)] + ['https_testssl_2']
        variants = [name + '_m5' for name in full]
        ordinary = ['https_testssl_1', 'https_interop', 'tls_test', 'http2_test']
        for current, expected in [('full', full), ('m5', variants)]:
            scope.CURRENT = current
            for preset, base in run.PRESETS:
                args = run.selection(preset)
                self.assertEqual(args[:-2], base)
                names = full + variants + ordinary
                actual = [n for n in names if not re.search(args[-1], n)]
                self.assertEqual(actual, expected + ordinary)
            for preset in ('linux-fuzz', 'linux-coverage', 'unknown'):
                self.assertEqual(run.selection(preset), scope.selection(run.DEFAULT_SELECT))

    def test_shell_rejects_scope_errors_before_building(self):
        for args in (['--scope'], ['--scope', 'typo'],
                     ['--scope', 'm5', '--scope', 'full']):
            result = subprocess.run(['sh', str(ROOT / 'tools/ci.sh'), 'build-test',
                                     'not-a-preset', *args], capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertNotIn('CMake', result.stdout + result.stderr)

    def test_shell_forwards_scope_to_shared_ctest_entry_point(self):
        directory = Path(self.tmp.name)
        for name, body in [('cmake', 'exit 0'), ('python3', 'echo "python: $*"')]:
            fake = directory / name
            fake.write_text('#!/bin/sh\n' + body + '\n')
            fake.chmod(0o755)
        env = dict(os.environ, PATH=self.tmp.name + ':' + os.environ['PATH'],
                   VTR_CI_LOGS=str(directory / 'logs'), VTR_CI_VERBOSE='1')
        for current in ('full', 'm5'):
            result = subprocess.run(['sh', str(ROOT / 'tools/ci.sh'), 'build-test',
                                     '--scope', current, 'fixture'], env=env,
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            log = directory / 'logs' / ('scope-m5' if current == 'm5' else '')
            self.assertIn('tools/ci/run.py ctest fixture --scope ' + current,
                          (log / 'build-test_fixture.log').read_text())

    def test_modes_propagate_scope_to_stage_and_status(self):
        for mode in ('outer', 'last-line', 'status'):
            with patch.object(sys, 'argv', ['run.py', mode, '--scope', 'm5']), \
                    patch.dict(run.TIERS, {'outer': (['fixture'], 30),
                                           'last-line': (['fixture'], 30)}), \
                    patch.dict(run.STAGES, {'fixture': lambda dl, dry: 0}), \
                    contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(run.main(), 0)
            self.assertIn('scope=m5', out.getvalue())
            self.assertEqual(out.getvalue().count('NOT RUN'), 2)
        with patch.object(run, 'stage_preset', return_value=0) as stage:
            run.preset_stage('linux-gcc')(run.Deadline(0), True)
            self.assertEqual(stage.call_args.args[1], run.selection('linux-gcc'))

    def test_real_stage_records_only_success_and_retains_selection(self):
        scope.CURRENT = 'm5'
        names = ['ordinary', 'https_tlsfuzzer_1_m5', 'unfinished']
        junit = ('<testsuite><testcase name="ordinary" status="run"/>'
                 '<testcase name="https_tlsfuzzer_1_m5" status="run">'
                 '<failure message="fixture failure"/></testcase></testsuite>')

        def execute(*args):
            Path(self.tmp.name, 'scope-m5/linux-gcc.junit.xml').write_text(junit)
            return 1, False

        with patch.object(run, 'stage_build', return_value=None), \
                patch.object(run, 'test_units', return_value=[(n, n) for n in names]), \
                patch.object(run, 'fresh_log', return_value=str(Path(self.tmp.name, 'log'))), \
                patch.object(run, 'run_cmd', side_effect=execute), \
                patch.object(run, 'excerpt', return_value=[]):
            result = run.stage_preset('linux-gcc', run.selection('linux-gcc'),
                                      run.Deadline(60), False)
        self.assertEqual(result.state, 'FAIL')
        self.assertEqual(set(run.Ledger('test-linux-gcc').data), {'ordinary'})
        data = json.loads(Path(self.tmp.name, 'scope-m5/linux-gcc.selection.json').read_text())
        self.assertEqual(data['selected'], names)
        self.assertEqual(data['not_run'], list(scope.DEFERRED))

    def test_ledgers_logs_and_evidence_are_isolated_both_directions(self):
        for current in ('full', 'm5'):
            scope.CURRENT = current
            ledger = run.Ledger('test-fixture')
            self.assertFalse(ledger.done('ordinary', 'same-fp'))
            ledger.record('ordinary', 'same-fp')
            ledger.save()
            scope.evidence(self.tmp.name, 'fixture', ['ordinary'])
            data = json.loads(Path(scope.state_dir(self.tmp.name),
                                   'fixture.selection.json').read_text())
            self.assertEqual(data, {'scope': current, 'selected': ['ordinary'],
                                   'not_run': list(scope.DEFERRED) if current == 'm5' else []})
            self.assertIn(scope.state_dir(self.tmp.name), scope.fresh_log(self.tmp.name, 'a'))
        for current in ('full', 'm5'):
            scope.CURRENT = current
            self.assertTrue(run.Ledger('test-fixture').done('ordinary', 'same-fp'))

    def test_actual_ctest_caller_retains_names_and_scope(self):
        scope.CURRENT = 'm5'
        tests = [{'name': 'https_tlsfuzzer_1_m5'}, {'name': 'https_interop'}]
        with patch.object(run.subprocess, 'run', return_value=subprocess.CompletedProcess(
                [], 0, json.dumps({'tests': tests}), '')), \
                patch.object(run.stale, 'stale_tests', return_value={}), \
                patch.object(run, 'ctest_streamed', return_value=(0, '')) as execute:
            self.assertEqual(run.run_ctest('linux-gcc'), 0)
        self.assertIn(scope.selection([])[-1], execute.call_args.args[0])
        data = json.loads(Path(self.tmp.name, 'scope-m5/linux-gcc.selection.json').read_text())
        self.assertEqual(data['selected'], [t['name'] for t in tests])
        self.assertEqual(data['not_run'], list(scope.DEFERRED))

    def test_not_run_reporting_is_explicit(self):
        scope.CURRENT = 'm5'
        with contextlib.redirect_stdout(io.StringIO()) as out:
            scope.announce()
        self.assertEqual(out.getvalue().count('NOT RUN'), 2)
        self.assertNotIn('passed', out.getvalue())

    def test_wrapper_partitions_keep_order_and_all_other_invocations(self):
        # Parse literal configuration only. Importing the suite would start peers.
        tree = ast.parse((ROOT / 'examples/https/tlsfuzzer_test.py').read_text())
        values = {n.targets[0].id: n.value for n in tree.body
                  if isinstance(n, ast.Assign) and isinstance(n.targets[0], ast.Name)
                  and n.targets[0].id in ('SCRIPTS', 'HEAVY')}
        scripts = [ast.literal_eval(n.elts[0]) for n in values['SCRIPTS'].elts]
        heavy = ast.literal_eval(values['HEAVY'])
        seen = []
        for part in (1, 2, 3):
            full = wrapper.tls_selection([f'{part}/3'])
            m5 = wrapper.tls_selection([f'{part}/3', '--scope', 'm5'])
            def select(config):
                return [s for i, s in enumerate(scripts)
                        if wrapper.selected(s, i, heavy, *config)]
            self.assertEqual(select(full), [s for i, s in enumerate(scripts)
                                           if heavy.get(s, i) % 3 == part - 1])
            expected = [s for s in select(full) if s != 'test-tls13-minerva']
            self.assertEqual(select(m5), expected)
            seen.extend(select(m5))
        self.assertEqual(len(seen), len(scripts) - 1)
        self.assertEqual(Counter(seen), Counter(s for s in scripts if s != 'test-tls13-minerva'))
        self.assertEqual(wrapper.testssl_selection(['2']), ['-U', '-E', '-c'])
        self.assertEqual(wrapper.testssl_selection(['2', '--scope', 'm5']), ['-E', '-c'])
        self.assertEqual(wrapper.testssl_selection(['1']), ['-p', '-s', '-f', '-P', '-S', '-h'])
        self.assertEqual(wrapper.testssl_selection([]), [])


if __name__ == '__main__':
    unittest.main()
