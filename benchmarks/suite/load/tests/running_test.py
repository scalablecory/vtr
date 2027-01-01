#!/usr/bin/env python3
"""running.py: when a case about shares is not judged, and how check.py hears of it."""
import contextlib
import io
import os
import re
import subprocess
import sys
import time
import unittest

import running

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../../tools'))
import check  # noqa: E402
import known_skips  # noqa: E402

# Away from the checks: a failure that quotes these words is a skip for who reads it.
CASE = r'(?m)^SKIPPED: .*\.test_it$'
WHY = (r'(?m)^SKIP: the computer is busy: other programs have its processors '
       r'\(%s; the load is \d+\.\d\)$')


def outcome(does, longest=0.0, words=()):
    """The exit status after one case that does this, and what was printed."""
    class Cases(unittest.TestCase):
        @running.judged
        def test_it(self):
            does(self)

    was = running.CROWD
    running.CROWD = running.Crowd()
    running.CROWD.longest, running.CROWD.words = longest, list(words)
    printed = io.StringIO()
    try:
        with contextlib.redirect_stdout(printed):
            result = unittest.TestResult()
            Cases('test_it').run(result)
            return running.ended(result), printed.getvalue()
    finally:
        running.CROWD = was


def fails(case):
    case.assertEqual(1, 2)


def late(_):
    raise subprocess.TimeoutExpired(['load'], 40)


class Judged(unittest.TestCase):
    def test_a_failure_with_time_for_the_test_is_one(self):
        for does in (fails, late):
            status, printed = outcome(does, 0.09)
            self.assertEqual(status, 1)
            # Not with the text, whose words would make this failure a skip for who reads them.
            self.assertTrue(printed == '')

    def test_a_failure_on_a_busy_computer_is_a_skip_that_is_known(self):
        for does, what in ((fails, '1 != 2'), (late, 'timed out after 40 seconds')):
            for how, why in (({'longest': 0.123}, 'this test waited 123 ms for one'),
                             ({'words': ['', 'Its threads stood in line']},
                              'the load tool says so'),
                             ({'words': ['Stood in line']}, 'the load tool says so'),
                             ({'words': ['something held it up']}, 'the load tool says so')):
                status, printed = outcome(does, **how)
                self.assertEqual(status, 0)  # by which check.py looks for the words
                self.assertIn(what, printed)
                self.assertTrue(re.search(CASE, printed))
                self.assertTrue(re.search(WHY % why, printed))
                # By itself and below ctest, which numbers each line.
                below = ''.join('7: %s\n' % line for line in printed.splitlines())
                for out, direct in ((printed, True), (below, False)):
                    self.assertTrue(check.outcome(0, out, direct) == 'skip')
                for name in ('load_machine_share_test', 'load_server_cpu_test'):
                    # On each computer, whatever its kernel.
                    for release in ('6.8.0-generic', '6.18-microsoft-standard-WSL2'):
                        self.assertEqual(known_skips.why('linux-gcc', name, printed,
                                                         known_skips.here(release=release)),
                                         'a busy computer judges no share')

    def test_what_passes_on_a_busy_computer_has_passed(self):
        self.assertEqual(outcome(lambda _: None, 9.0, ['stood in line']), (0, ''))

    def test_no_case_at_all_is_a_failure(self):
        self.assertEqual(running.ended(unittest.TestResult()), 1)

    def test_what_held_an_earlier_case_up_says_nothing_of_the_next(self):
        crowd = running.Crowd()
        crowd.begin()
        for _ in range(500):  # it looks at the clock a hundred times a second
            if crowd.longest > 0:
                break
            time.sleep(0.01)
        self.assertGreater(crowd.longest, 0)
        crowd.longest, crowd.words = 9.0, ['stood in line']
        crowd.begin()
        self.assertEqual(crowd.words, [])
        self.assertLess(crowd.longest, 9)


if __name__ == '__main__':
    unittest.main()
