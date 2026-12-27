"""tools/gate_watch.py: what a gate says while a step takes too long. The clock is a number that
the test sets, and the log and ctest's record of times are files of its own."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import gate_price  # noqa: E402
import gate_progress  # noqa: E402
import gate_watch  # noqa: E402


class Watch(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.dir = Path(there.name)
        costs = self.dir / 'Testing' / 'Temporary' / 'CTestCostData.txt'
        costs.parent.mkdir(parents=True)
        costs.write_text('quick 3 1.0\nlong 3 20.0\n---\n')
        self.log = self.dir / 'log'
        self.clock = 0.0
        self.progress = gate_progress.Progress(['a', 'b'])
        self.watch = gate_watch.Watch(self.progress, now=lambda: self.clock)

    def at(self, clock, log=None):
        """What a look says at that time, after `log` was added to the log."""
        self.clock = clock
        if log is not None:
            with open(self.log, 'a', encoding='utf-8') as f:
                f.write(log)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.watch.look()
        return out.getvalue()

    def test_a_test_far_past_its_usual_time_is_named_and_again_after_twice_that(self):
        with self.watch.tests(str(self.log), str(self.dir), 'tests p c'):
            self.assertEqual(self.at(1), '')  # no log yet
            self.assertEqual(self.at(2, '      Start  1: quick\n      Start 2: long\n'), '')
            self.assertEqual(self.at(31), '')
            self.assertEqual(self.at(32), '[note] tests p c: quick is still running after 30.0 s, '
                                          'usually 1.0 s\n')
            self.assertEqual(self.at(61), '')
            self.assertIn('quick is still running after 60.0 s', self.at(62))
            self.assertEqual(self.at(101), '')
            self.assertEqual(self.at(102), '[note] tests p c: long is still running after 100.0 '
                                           's, usually 20.0 s\n')

    def test_a_test_that_ended_is_not_named_nor_one_after_its_step(self):
        with self.watch.tests(str(self.log), str(self.dir), 'tests p c'):
            self.at(0, '    Start 1: quick\n    Start 2: other\n1: Start 9: said\n')
            self.assertEqual(
                self.at(119, '1/2 Test #1: quick ......   Passed    0.50 sec\n'), '')
            self.assertEqual(self.at(120), '[note] tests p c: other is still running after 2 min '
                                           '00 s, and it has no recorded time here\n')
        self.assertEqual(self.at(500), '')

    def test_a_line_that_is_half_written_is_read_when_it_is_whole(self):
        with self.watch.tests(str(self.log), str(self.dir), 'tests p c'):
            self.at(0, '    Start 1: qui')
            self.at(10, 'ck\n')
            self.assertEqual(self.at(39), '')
            self.assertIn(' quick is still running after 30.0 s', self.at(40))

    def test_a_gate_that_passes_the_time_of_a_batch_s_end_says_so_once(self):
        self.assertEqual(self.at(gate_price.LIMIT), '')
        with contextlib.redirect_stdout(io.StringIO()):
            self.progress.start('a')
        self.assertEqual(self.at(gate_price.LIMIT + 1), '[note] this gate has passed the 20 '
                         'minutes for the end of a batch, with 1 of its 2 steps still to start\n')
        self.assertEqual(self.at(gate_price.LIMIT + 500), '')

    def test_the_last_step_is_called_so(self):
        self.progress.left = []
        self.assertIn('with its last step running', self.at(gate_price.LIMIT + 1))

    def test_a_thread_looks_until_the_gate_s_summary(self):
        with patch.object(gate_watch, 'EVERY', 0.001), \
                patch.object(self.watch, 'look', side_effect=self.watch.stop) as look:
            self.watch.start()
            self.assertTrue(self.watch._ended.wait(20))
            look.assert_called()
        self.progress.watch = gate_watch.Watch(self.progress)
        self.progress.summary()
        self.assertTrue(self.progress.watch._ended.is_set())


if __name__ == '__main__':
    unittest.main()
