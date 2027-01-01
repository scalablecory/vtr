"""hv_signals.py: what ends a phase, and what its table calls counted. No machine is started."""
import contextlib
import datetime
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
_SPEC = importlib.util.spec_from_file_location(
    'hv_signals', ROOT / 'tools' / 'hyperv' / 'hv_signals.py')
hv_signals = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(hv_signals)
count_runs = hv_signals.count_runs

BEGAN = datetime.datetime(2026, 12, 31, 12, 0, 0).timestamp()


class Phases(unittest.TestCase):
    def phase(self, port, ends, alive=None, step=5):
        """What is said of a phase whose calls take `step` seconds and end as `ends` says."""
        clock, asked = [100.0], []
        ends = iter(ends)

        def call(command, **_):
            asked.append(command)
            clock[0] += step
            end = next(ends)
            if isinstance(end, Exception):
                raise end
            return mock.Mock(returncode=end, stderr=b'why')

        machine = mock.Mock(address='172.20.1.2', alive=alive or (lambda: True))
        with mock.patch.object(hv_signals.time, 'monotonic', lambda: clock[0]), \
                mock.patch.object(hv_signals.subprocess, 'run', call):
            said = hv_signals.phase(machine, port, '/')
        return said, asked

    def test_no_call_is_begun_after_its_time(self):
        said, asked = self.phase(80, [0] * 9)
        self.assertEqual((said, len(asked)), ('5 calls', 5))  # at 0, 5, 10, 15 and 20 s of 22

    def test_a_stream_is_asked_for_what_is_left_and_ends_by_its_time(self):
        said, asked = self.phase(19, [28], step=21.5)
        self.assertEqual(said, '1 calls')
        self.assertEqual(asked[0][asked[0].index('--max-time') + 1], '22')

    def test_an_answer_that_needs_all_its_time_is_a_failure(self):
        said, asked = self.phase(80, [0, 28])
        self.assertEqual((said, len(asked)), ('curl ended with 28 at call 2: why', 2))

    def test_a_machine_that_is_gone_is_not_asked(self):
        alive = iter([True, False])
        said, asked = self.phase(80, [0], lambda: next(alive))
        self.assertEqual((said, len(asked)), ('the machine is gone, after 1 calls', 1))

    def test_a_call_that_does_not_end_is_given_up(self):
        said, _ = self.phase(80, [subprocess.TimeoutExpired('curl', 30)])
        self.assertEqual(said, 'call 1 was given up after 30 s')


class Table(unittest.TestCase):
    def read(self, seconds, marks):
        """The table of a folder in which each of `seconds` is (second, frames, hypercalls)."""
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'host').mkdir()
            names = ['(PDH)', *(count_runs.PROCESSOR + each for each in count_runs.ASKED),
                     *(count_runs.ADAPTER.replace('*', 'vtr-test_x') + each
                       for each in count_runs.FRAMES)]
            lines = [names]
            for second, frames, calls in seconds:
                at = datetime.datetime.fromtimestamp(BEGAN + second)
                lines.append([at.strftime('%m/%d/%Y %H:%M:%S.000')]
                             + [calls if each == count_runs.CALLS else 50
                                for each in count_runs.ASKED] + [frames, 7])
            (Path(folder) / 'host/host-000.csv').write_text(
                '\n'.join(','.join('"%s"' % each for each in line) for line in lines) + '\n',
                encoding='utf-8')
            if marks is not None:
                (Path(folder) / 'marks.json').write_text(json.dumps(
                    [[name, BEGAN + began, BEGAN + over] for name, began, over in marks]),
                    encoding='utf-8')
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                status = hv_signals.main([folder, '--read'])
            return status, [line.split() for line in out.getvalue().splitlines()[1:]]

    THREE = ('a', 0, 10), ('b', 10, 20), ('c', 20, 30)

    def test_each_phase_has_its_own_seconds_and_not_those_at_its_ends(self):
        seconds = [(at, 9000, 9000) for at in (1, 2, 9, 10, 11, 12, 19, 20, 22, 29)]
        seconds += [(at, 1000, 1000) for at in (3, 5, 8)]
        seconds += [(at, 3000, 2000) for at in (13, 15)] + [(25, 2000, 180)]
        status, rows = self.read(sorted(seconds), self.THREE)
        self.assertEqual(rows, [['a', '3', '1000', '1000', '1.000'],
                                ['b', '2', '3000', '2000', '0.667'],
                                ['c', '1', '2000', '180', '0.090']])
        self.assertEqual(status, 0)

    def test_a_phase_without_frames_was_not_counted(self):
        status, rows = self.read([(5, 1000, 900), (15, 100, 90), (25, 1000, 90)], self.THREE)
        self.assertEqual(rows[1], ['b', 'nothing', 'was', 'counted'])
        self.assertEqual((len(rows), status), (3, 1))

    def test_a_run_that_was_cut_short_is_no_success(self):
        seconds = [(5, 1000, 900), (15, 1000, 90)]
        status, rows = self.read(seconds, self.THREE[:2])
        self.assertEqual((len(rows), status), (2, 1))
        status, rows = self.read(seconds, None)
        self.assertEqual((rows, status), ([], 1))


class Start(unittest.TestCase):
    def test_a_folder_that_is_there_is_refused_before_a_machine_starts(self):
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(hv_signals.hv_traffic, 'Run') as started, \
                self.assertRaisesRegex(SystemExit, 'is there already'):
            hv_signals.main([folder])
        started.assert_not_called()


if __name__ == '__main__':
    sys.exit(unittest.main())
