"""uProf's wrapper with --counters, on a fake of the installed runner; no Windows."""
import importlib.util
import json
import os
from pathlib import Path
import threading
import time
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location(
    'win_counters_test_base', Path(__file__).with_name('test_uprof.py'))
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
uprof, win_counters = base.uprof, base.win_counters


class Counted(base.Fixture):
    def setUp(self):
        super().setUp()
        self.runner, self.inbox = self.root / 'runner', self.root / 'inbox'
        self.refused = self.runner / 'out/result.json'
        self.refused.parent.mkdir(parents=True)
        (self.runner / 'config.json').write_text(
            '\ufeff' + json.dumps({'inbox': str(self.inbox)}), encoding='utf-8')
        self.args = ['--runner', str(self.runner)] + self.args + ['--counters', 'windows']
        self.requests, self.answer = [], {}
        self.set('start_task', self.start)
        self.set('wsl_path', Path)
        self.set('START_S', 0.3)
        self.set('READ_S', 5)

    def set(self, name, value):
        patch = mock.patch.object(win_counters, name, value)
        patch.start()
        self.addCleanup(patch.stop)

    def start(self):
        """The scheduled task: records until the stop file is there, then answers."""
        request = json.loads((self.inbox / 'request.json').read_text())
        self.requests.append(request)
        out = self.runner / 'out' / request['id']
        out.mkdir()
        (out / 'started').write_text('recording')
        thread = threading.Thread(target=self.finish, args=(request, out))
        self.addCleanup(thread.join)
        thread.start()

    def finish(self, request, out):
        deadline = time.monotonic() + 10
        while not (self.inbox / (request['id'] + '.stop')).exists():
            if time.monotonic() > deadline:
                return
            time.sleep(0.01)
        # As the kernel names it: a volume and not a drive, in whatever case.
        folder = f'\\Device\\Disk3{self.stage}/sample-{os.getpid()}'.upper()
        ours = {'image': folder + '\\bench.exe', 'counts': [100, 300, 40, 1, 50, 5]}
        threads = [ours, dict(ours, counts=[100, 100, 0, 0, 0, 0]),
                   {'image': '\\Device\\Disk3\\other\\bench.exe', 'counts': [7] * 6}]
        result = {'ok': True, 'ended': 'stopped', 'error': '', 'threads': threads,
                  'counters': request['counters'], **self.answer}
        (out / 'part').write_text('\ufeff' + json.dumps(result), encoding='utf-8')
        (out / 'part').rename(out / 'result.json')

    def stops(self):
        return list(self.inbox.glob('*.stop'))

    def test_the_programs_threads_are_added_up_and_no_others(self):
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        data = json.loads((self.output / 'sample/manifest.json').read_text())
        self.assertEqual(data['runs'][0]['counters'], {'windows': [
            ['TotalCycles', 200], ['InstructionRetired', 400], ['BranchInstructions', 40],
            ['BranchMispredictions', 1], ['DcacheAccesses', 50], ['DcacheMisses', 5]]})
        lines = [' '.join(line.split()) for line in out.splitlines()]
        for said in ('windows, median of 1 count /op /1000 instr spread',
                     'InstructionRetired 400 4 1000 0.0%', 'DcacheMisses 5 0.05 12.5 0.0%',
                     'instructions a cycle 2.00', 'branches mispredicted 2.500%'):
            self.assertIn(said, lines)
        self.assertEqual(self.requests[0]['program'], 'bench.exe')
        self.assertEqual(self.requests[0]['seconds'], 125)
        self.assertEqual(self.stops(), [])

    def test_without_counters_the_runner_is_not_started(self):
        self.args = self.args[:-2]
        self.assertEqual(self.run_tool()[0], 0)
        self.assertEqual(self.requests, [])

    def test_each_set_has_a_run_of_its_own_and_so_have_the_named_counters(self):
        code, out = self.run_tool('--counters', 'memory', '--counter', 'IcacheMisses')
        self.assertEqual(code, 0, out)
        self.assertEqual([r['counters'] for r in self.requests], [
            list(win_counters.SETS['windows']), list(win_counters.SETS['memory']),
            ['IcacheMisses']])
        self.assertIn('chosen, median of 1', out)

    def test_every_set_fits_one_run_and_its_events_are_defined(self):
        win_counters.require(self.runner, 1, win_counters.SETS)
        for names in win_counters.SETS.values():
            self.assertTrue(set(names) & set(win_counters.INSTRUCTIONS))

    def test_an_event_that_windows_does_not_keep_as_defined_is_refused(self):
        kept = win_counters.registry_text()
        for said, text, name in (
                ('AMD_OPS', kept.replace('0xc1\n', '0xc2\n'), 'AMD_OPS'),
                ('AMD_DTLB_WALKS', kept.replace('0xf0', '0xff'), 'AMD_DTLB_WALKS'),
                ('AMD_CYCLES', '', 'AMD_CYCLES'), ('AMD_IC_MISSES', kept, 'AMD_IC_MISSES')):
            with self.subTest(said=said):
                self.set('registry_text', lambda text=text: text)
                code, out = self.run_tool('--counter', name)
                self.assertEqual(code, 1)
                self.assertIn('not in the registry', out)
                self.assertIn(said, out)
                self.assertFalse(self.output.exists())

    def test_the_table_has_the_median_and_how_far_the_runs_are_apart(self):
        runs = [{'AMD_INSTRUCTIONS': n, 'AMD_OPS': 0} for n in (1000, 900, 1100)]
        lines = [line.split() for line in win_counters.table('x', runs, None)]
        self.assertEqual(lines[1], ['AMD_INSTRUCTIONS', '1000', '-', '1000', '20.0%'])
        self.assertEqual(lines[2], ['AMD_OPS', '0', '-', '0', '-'])

    def test_doctor_tells_another_runner_and_a_missing_event(self):
        ours = (win_counters.HERE / 'runner.ps1').read_bytes()
        for script, said in ((ours, 'runner: installed\n'), (b'other', 'but not the runner.ps1')):
            (self.runner / 'runner.ps1').write_bytes(script)
            self.args = self.args[:6] + ['doctor']
            self.stage.mkdir(exist_ok=True)
            code, out = self.run_tool()
            self.assertEqual(code, 0, out)
            self.assertIn(said, out)
            self.assertIn('--counters core: ready', out)
        self.set('registry_text', lambda: '')
        out = self.run_tool()[1]
        self.assertIn('--counters core: not in the registry: AMD_CYCLES', out)
        self.assertIn('--counters windows: ready', out)

    def test_counts_of_zero_are_failed(self):
        folder = f'{self.stage}/sample-{os.getpid()}'
        self.answer = {'counters': ['A'],
                       'threads': [{'image': folder + '\\bench.exe', 'counts': [0]}]}
        self.fails('nothing was counted')

    def test_a_failure_of_the_runner_is_failed(self):
        self.answer = {'ok': False, 'error': '3 events or buffers were lost'}
        self.fails('3 events or buffers were lost')

    def test_a_recording_that_ended_before_the_program_is_failed(self):
        self.answer = {'ended': 'time was up'}
        self.fails('stopped before the program ended')

    def test_a_refused_request_is_failed_with_its_reason(self):
        self.set('start_task', lambda: self.refused.write_text('{"error": "bad counter name"}'))
        self.fails('bad counter name')

    def test_an_old_refusal_is_not_read_and_a_late_runner_is_told_to_stop(self):
        self.refused.write_text('{"error": "an old one"}')
        self.set('start_task', lambda: None)
        self.fails('did not start')
        self.assertEqual(len(self.stops()), 1)

    def test_a_program_that_fails_ends_the_recording_and_is_stopped(self):
        self.bench.write_text(self.bench.read_text().replace(
            'else:', 'elif Path("fail").exists():\n    sys.exit(4)\nelse:'))

        def start():
            (next(self.stage.iterdir()) / 'fail').touch()
            self.start()
        self.set('start_task', start)
        data = self.fails('counted-windows exited 4')
        self.assertEqual(self.stopped, [data['staged']])
        self.assertEqual(len(self.stops()), 1)

    def test_a_benchmark_without_its_result_line_is_failed(self):
        with mock.patch.object(uprof, 'require_result', side_effect=[None, ValueError('no line')]):
            self.fails('no line')

    def test_what_the_runner_cannot_do_is_refused_before_anything_runs(self):
        for text, extra in (('600 s at most', ['--timeout', '596']), ('not installed', [])):
            with self.subTest(text=text):
                if not extra:
                    (self.runner / 'config.json').unlink()
                code, out = self.run_tool(*extra)
                self.assertEqual(code, 1)
                self.assertIn(text, out)
                self.assertFalse(self.output.exists())

    def test_old_stop_files_are_removed_and_new_ones_kept(self):
        self.inbox.mkdir()
        old, new = self.inbox / 'old.stop', self.inbox / 'new.stop'
        old.touch()
        new.touch()
        os.utime(old, (1, 1))
        self.assertEqual(self.run_tool()[0], 0)
        self.assertEqual(self.stops(), [new])


if __name__ == '__main__':
    unittest.main()
