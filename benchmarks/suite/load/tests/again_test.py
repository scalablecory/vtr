#!/usr/bin/env python3
"""suite_check.py --again with tries that are made up: when it stops, what its verdict rests on,
and which files it keeps and leaves alone. No server and no database runs.

Usage: again_test.py
"""
import contextlib
import io
import os
import signal
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import suite  # noqa: E402
import suite_check  # noqa: E402
import again  # noqa: E402,I001  # after suite, which knows the folder of `place`


def text_in(folder, name):
    with open(os.path.join(folder, name), encoding='utf-8') as f:
        return f.read()


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='again-test-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name

    def again(self, *answers, flags=(), **more):
        """main(), whose tries take half a minute each and note these cells: its status, what it
        says, and the commands. A number is the status of a try that noted nothing, and a pair both.
        When the answers are used up, the tries go right."""
        left, commands = list(answers), []

        def part(command, out, _):
            folder, its = command[2], left.pop(0) if left else ''
            status, noted = its if isinstance(its, tuple) else (
                (its, None) if isinstance(its, int) else (0, its))
            commands.append(command)
            with open(out, 'w', encoding='utf-8') as said:
                said.write('the part says %s\n' % (its,))
            with open(os.path.join(folder, 'said-tokio.txt'), 'a', encoding='utf-8') as said:
                said.write('try %d: the server says %s\n' % (len(commands), its))
            if noted is not None:
                suite.keep_json(suite_check.cells_file(folder, 'tokio', '--windows' in flags),
                                {'me h2': noted})
            return status
        words = {'servers': 'tokio', 'rows': 'me', 'ways': 'h2', 'again': '1', **more}
        self.addCleanup(signal.signal, signal.SIGTERM, signal.getsignal(signal.SIGTERM))
        with mock.patch.object(suite_check, 'stale_of', lambda *_: []), \
                mock.patch.object(suite_check, 'take_windows'), \
                mock.patch.object(suite_check.place, 'take', lambda *_, **__: None), \
                mock.patch.object(suite_check, 'bench_of', lambda name: self.folder), \
                mock.patch.object(suite_check, 'run_part', part), \
                mock.patch.object(suite, 'one_of_each_core', lambda _: list(range(8))), \
                mock.patch.object(again.time, 'monotonic', lambda: 30.0 * len(commands)), \
                mock.patch.object(sys, 'argv', ['suite_check.py', self.folder, *flags, *(
                    word for name, its in words.items() for word in ('--' + name, its))]), \
                contextlib.redirect_stdout(io.StringIO()) as page:
            return suite_check.main(), page.getvalue(), commands

    def test_it_ends_at_the_first_wrong_try_and_says_what_all_sides_said_of_that_one(self):
        status, page, commands = self.again('', '2 requests went wrong')
        self.assertEqual((status, len(commands)), (1, 2))
        for words in ('tokio, me, h2: Try 2, after 1.0 minutes, did not go right: 2 requests went',
                      'Those before it: 1 ok', 'part-tokio.txt:\n  the part says 2 requests',
                      'said-tokio.txt:\n  try 2: the server says 2 requests'):
            self.assertIn(words, page)
        self.assertNotIn('try 1:', page)  # the server's file gets the lines of every start
        self.assertEqual(self.again('2 requests went wrong')[1].count('Those before it'), 0)

    def test_it_ends_when_its_time_is_over_and_says_what_it_can_have_missed(self):
        status, page, commands = self.again(again='5')
        self.assertEqual((status, len(commands)), (0, 10))
        self.assertIn('10 tries in 5.0 minutes, and each went right (10 ok)', page)
        self.assertIn('comes in 26 % of the tries', page)  # 0.74 to the 10th is 0.05
        self.assertEqual(page.count('so far, and each went right'), 4)  # a line a minute
        self.assertNotIn('the server says', page)
        # A try that takes longer than the time is one all the same.
        self.assertEqual(len(self.again(again='0.1')[2]), 1)

    def test_a_share_that_says_nothing_of_the_server_is_no_wrong_answer(self):
        open_share = '%s: it moves' % suite_check.share_cell.OPEN
        self.assertEqual(suite_check.share_cell.word_of(open_share), suite_check.share_cell.OPEN)
        status, page, _ = self.again(open_share, '', '', again='1.5')
        self.assertEqual(status, 0)
        self.assertIn('(2 ok, 1 open)', page)

    def test_a_try_that_broke_off_or_noted_nothing_did_not_go_right(self):
        for answer, why in ((1, 'the check broke off: the part says 1'),
                            ((1, ''), "the check broke off: the part says (1, '')"),
                            ((1, 'the server ended'), 'the server ended\n'),
                            (0, 'the check ended without a word of this cell')):
            status, page, _ = self.again(answer)
            self.assertEqual(status, 1)
            self.assertIn('Try 1, after 0.5 minutes, did not go right: ' + why, page)

    def test_the_files_of_a_fault_and_the_table_of_the_folder_are_left_alone(self):
        kept = suite_check.cells_file(self.folder, 'tokio', False)
        suite.keep_json(kept, {'buy h2': 'of an earlier run'})
        _, page, commands = self.again('2 requests went wrong')
        fault = commands[0][2]
        self.assertEqual(os.path.dirname(fault), self.folder)
        self.assertIn('are in %s.' % fault, page)
        _, _, commands = self.again('', '')
        self.assertNotEqual(commands[0][2], fault)
        self.assertIn('2 requests', text_in(fault, 'said-tokio.txt'))
        self.assertEqual(suite.read_json(kept), {'buy h2': 'of an earlier run'})

    def test_only_the_end_of_a_long_text_is_told(self):
        with open(os.path.join(self.folder, 'a.txt'), 'w', encoding='utf-8') as f:
            f.write(''.join('line %d\n' % i for i in range(40)))
        with open(os.path.join(self.folder, 'b.txt'), 'w', encoding='utf-8'):
            pass
        lines = again.said_in(self.folder)
        self.assertEqual(lines[:3], ['', 'a.txt, its last 15 of 40 lines:', '  line 25'])
        self.assertEqual(lines[-4:], ['  line 39', '', 'b.txt:', '  it is empty'])

    def test_what_is_no_single_cell_is_refused_before_anything_starts(self):
        for more, why in (({'rows': 'me,buy'}, 'these options ask 2'),
                          ({'ways': 'h2,h3'}, 'these options ask 2'),
                          ({'servers': 'tokio,vtr'}, '--again is for one cell'),
                          ({'servers': 'tokio', 'rows': 'two'}, 'this cell cannot be asked'),
                          ({'again': '0'}, 'more than 0'), ({'again': 'nan'}, 'more than 0'),
                          ({'again': 'inf'}, 'more than 0')):
            with self.assertRaisesRegex(suite.Cannot, why), \
                    mock.patch.object(suite, 'not_there', lambda _, row, way, on: (
                        'not with %d' % on if on > 1 else '')):
                self.again(**more)
        self.assertEqual(os.listdir(self.folder), [])

    def test_normal_priority_is_for_one_server_on_windows(self):
        self.assertIn('--normal-priority', self.again(
            flags=('--windows', '--normal-priority'))[2][0])
        self.assertNotIn('--normal-priority', self.again(flags=('--windows',))[2][0])
        for flags, more in ((('--normal-priority',), {}),
                            (('--normal-priority', '--windows'), {'servers': 'tokio,vtr'})):
            with self.assertRaisesRegex(suite.Cannot, 'for one server on Windows'):
                self.again(flags=flags, **more)


if __name__ == '__main__':
    unittest.main()
