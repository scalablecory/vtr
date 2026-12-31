#!/usr/bin/env python3
"""../../share_cell.py with loads that are made up: which word a cell of shares gets, and what the
page says of how far each server's share moved.

Usage: share_cell_test.py
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
import share_cell  # noqa: E402

OFF = 'not the share asked for'
FULL = 'not reached: at most 33.2 % of 4 processors, all full'


def load(share, used, seconds=20, moves=None, doubts=()):
    """One load of the tool's file at `share` percent, which used `used` percent of them."""
    return {'asked': {'server_cpu': share, 'seconds': seconds}, 'missing': '',
            'doubts': list(doubts), 'runs': [{'server_share': used / 100}],
            **({} if moves is None else {'share_moves': moves / 100})}


def none(share, why):
    return {'asked': {'server_cpu': share, 'seconds': 4}, 'missing': why, 'doubts': [], 'runs': []}


class Test(unittest.TestCase):
    def test_a_share_may_move_as_far_as_the_load_tool_says_it_may(self):
        # The numbers of load_share_test.cpp, without its upper limit of 20 s.
        self.assertEqual([share_cell.seconds_for(*each) for each in (
            (0, 0.25), (0.0249, 0.25), (0.0498, 0.5), (0.0498, 0.75), (0.045, 0.25))],
            [0, 9, 9, 9, 30])
        self.assertEqual([share_cell.may_move(each) for each in (0.05, 0.25, 0.75)],
                         [0.01, 0.025, 0.05])

    def test_three_shares_that_were_right_are_ok(self):
        loads = [load(25, 24.1, 1), load(50, 51, 1), load(75, 77, 18, 7)]
        self.assertEqual(share_cell.text_of(loads), '')
        self.assertEqual(share_cell.word_of(''), 'ok')

    def test_a_share_that_hit_is_open_when_it_moves_too_far_for_its_run(self):
        # 7.4 points take 20 s at 75 %, and 7.5 take 21.
        self.assertEqual(share_cell.open_shares([load(75, 75, 20, 7.4)]), [])
        lucky = load(75, 75, 20, 7.5)
        self.assertEqual(share_cell.open_shares([load(25, 25, 1), lucky]), [lucky])
        self.assertEqual(share_cell.text_of([lucky]),
                         'open: 75 % was asked for and 75.0 % measured. The share moves by up to '
                         '7.5 points from one second to the next, and by that alone a run of 20 s '
                         'can hit or miss. To tell, it would take 21 s')

    def test_a_miss_is_open_up_to_what_the_movement_explains(self):
        # 5 points may be missed, and 9.5 a second explain 6.0 more in 20 s.
        for used, is_open in ((86.0, True), (86.1, False), (64.0, True), (63.9, False)):
            missed = load(75, used, 20, 9.5, [OFF])
            self.assertEqual(share_cell.open_shares([missed]), [missed] if is_open else [], used)
        # A short run explains more, and at 25 % half as much may be missed.
        self.assertTrue(share_cell.missed_by_chance(load(75, 93, 4, None, [OFF]), 0.095))
        self.assertFalse(share_cell.missed_by_chance(load(25, 33.6, 20, None, [OFF]), 0.095))
        self.assertTrue(share_cell.missed_by_chance(load(25, 33.4, 20, None, [OFF]), 0.095))
        # One whose run was long enough can miss too, and nothing longer is named.
        self.assertTrue(share_cell.text_of([load(25, 22.2, 6, 2, [OFF])]).endswith(
            'a run of 6 s can hit or miss'))

    def test_the_largest_movement_of_the_cell_explains_each_miss(self):
        calm, wild = load(25, 32.4, 4, 0.4, [OFF]), load(75, 69.6, 20, 16.8, [OFF])
        self.assertEqual(share_cell.open_shares([calm]), [])
        self.assertEqual(share_cell.open_shares([calm, load(50, 49.9, 1), wild]), [calm, wild])
        self.assertIn('25 % was asked for and 32.4 % measured, 75 % was asked for and 69.6 % '
                      'measured. The share moves by up to 16.8 points',
                      share_cell.text_of([calm, wild]))

    def test_what_was_in_the_way_of_the_tool_is_not_the_servers_movement(self):
        for doubt in ('rate not held', 'the tool stood in line', 'the tool stood still'):
            self.assertFalse(share_cell.missed_by_chance(
                load(75, 82, 20, 9.5, [OFF, doubt]), 0.095), doubt)
        self.assertTrue(share_cell.missed_by_chance(
            load(75, 82, 20, 9.5, [OFF, 'a thread of the server was full']), 0.095))
        self.assertFalse(share_cell.missed_by_chance(load(75, 82, 20, None, [OFF]), 0))

    def test_a_full_server_is_told_by_how_many_shares_it_reached(self):
        loads = [load(25, 25, 1), none(50, FULL), none(75, FULL)]
        why = '1 of 3: not reached: 50 and 75 %, at most 33.2 % of 4 processors, all full'
        self.assertEqual((share_cell.text_of(loads), share_cell.word_of(why)), (why, '1 of 3'))
        self.assertTrue(share_cell.text_of([load(25, 25, 1), load(50, 50, 1),
                                            none(75, FULL)]).startswith('2 of 3: '))
        # A machine whose way was full is told so too.
        way = ("the way to the machine was full (Windows' processor 5 spent 98 % on the network) "
               'at 94,055 requests a second, the machine at 78.2 % of 1 processor')
        self.assertEqual(share_cell.text_of([load(25, 25, 1), load(50, 50, 1), none(
            75, 'not reached: ' + way)]), '2 of 3: not reached: 75 %, ' + way)
        nobody = 'nobody was full: at most 42.9 % of 4 processors'
        self.assertEqual(share_cell.text_of([load(25, 25, 1), *(
            none(share, 'not reached: ' + nobody) for share in (50, 75))]),
                         '1 of 3: not reached: 50 and 75 %, ' + nobody)
        # For any other reason it is none of these words, and what is open is told before.
        self.assertEqual(share_cell.limits_text([none(75, 'the tool was busy')]), '')
        self.assertTrue(share_cell.text_of([load(25, 25, 20, 9), *loads[1:]]).startswith('open: '))

    def test_a_tool_that_was_the_limit_is_named_with_its_threads_and_its_rate(self):
        # As load/shares.cpp writes them, of a machine with 8 cores and of one with 1.
        said = (
            '  as many requests as are answered, 734,158 a second: 58 % of 8 processors\n'
            '  as many requests as are answered, 812,345 a second: 66 % of 8 processors\n'
            '  900,001 requests a second: 61.0 %\n'
            'load: the server does not stay at 75 %. The most was 66.8 % of 8 processors, core 3 '
            "at 71.2 %, the load tool at 90.1 %, Windows' processor 5 at 60.0 % for devices. The "
            "tool's own threads were busy for 91 % of the time, and one of them for 97 %: give it "
            'more --threads, or processors that the server does not use\n')
        loads = [load(25, 25, 1), load(50, 50, 1), none(75, share_cell.TOOL_BUSY)]
        share_cell.name_the_tool(loads, 6, said)
        why = share_cell.text_of(loads)
        self.assertEqual(why, (
            '2 of 3: not reached: 75 %, the load tool was the limit with 6 threads, busy for 91 % '
            'of the time, and one of them for 97 %, at 812,345 requests a second; the server was '
            'at 66.8 % of 8 processors at most'))
        self.assertEqual(share_cell.word_of(why), '2 of 3')
        self.assertIn(share_cell.suite_page.TOOL_LIMIT, share_cell.suite_page.NOT_THE_SERVERS)
        one = ('  as many requests as are answered, 38,134 a second: 67 % of 1 processor\n'
               'load: the server does not stay at 75 %. The most was 66.8 % of 1 processor. The '
               "tool's own threads were busy for 79 % of the time: give it more --threads\n")
        loads = [none(75, share_cell.TOOL_BUSY)]
        share_cell.name_the_tool(loads, 1, one)
        self.assertIn('with 1 thread, busy for 79 % of the time, at 38,134 requests a second; the '
                      'server was at 66.8 % of 1 processor at most', loads[0]['missing'])

    def test_a_busy_tool_that_said_no_numbers_and_every_other_reason_stay_faults(self):
        rate = '  as many requests as are answered, 5,000 a second: 20 % of 1 processor\n'
        why = ('load: the server does not stay at %d %%. The most was 20.0 %% of 1 processor. The '
               "tool's own threads were busy for 90 %% of the time: give it more --threads\n")
        for reason, said in ((share_cell.TOOL_BUSY, rate), (share_cell.TOOL_BUSY, why % 75),
                             (share_cell.TOOL_BUSY, rate + why % 50),
                             ('it was held up, and is not full', rate + why % 75), ('', '')):
            loads = [none(75, reason)]
            share_cell.name_the_tool(loads, 4, said)
            self.assertEqual(loads[0]['missing'], reason)

    def test_a_reason_without_a_word_is_a_fault(self):
        for why in ('75 % was asked for and 92.4 % measured',
                    '3 of 80 requests never had an answer', 'not reached: 75 %', 'opened no page'):
            self.assertEqual(share_cell.word_of(why), '', why)
        self.assertEqual(share_cell.word_of('open: 75 % was'), 'open')

    def test_all_tries_of_a_share_are_told(self):
        first = [load(25, 18.5, 1), none(50, 'it was held up'), load(75, 74, 1)]
        again = [load(25, 32.4, 4, 0.4), load(50, 49, 20, 12)]
        self.assertEqual(share_cell.tries_text(first, again),
                         '25 %: 18.5 (1 s), 32.4 (4 s), moves by 0.4; '
                         '50 %: none (it was held up), 49.0 (20 s), moves by 12.0')
        self.assertEqual(share_cell.tries_text([], [none(75, 'the tool was busy')]),
                         '75 %: none (the tool was busy)')

    def test_the_page_says_how_far_each_server_moved_and_how_many_are_open(self):
        jumps = share_cell.moved([load(25, 25, 1), load(50, 50, 20, 9), load(75, 75, 20, 24)])
        self.assertEqual(jumps, {'open': 2, 'by': 0.24, 'at': 75})
        self.assertEqual(share_cell.moved([]), {'open': 0, 'by': 0, 'at': 0})
        still = share_cell.moved([load(50, 50, 4, 1.5)])
        titles = {'a': 'A', 'b': 'B', 'c': 'C', 'm': 'M'}
        cells = {'a': [('shares, h2', 3, still), ('shares, h3', 3, jumps)],
                 'b': [('shares, h2', 3, None)], 'c': [('shares, h2', 3, share_cell.moved([]))],
                 'm': [('shares, h2', 3, jumps)]}
        lines, many = share_cell.movement_lines(cells, titles, ['a', 'b', 'c'])
        self.assertEqual((lines[len(share_cell.MOVES):], many), ([
            'A: up to 24.0 at 75 % (shares, h3); 2 of its 6 shares open',
            'B: none was looked for again; 0 of its 3 shares open',
            'C: nobody knows how far; 0 of its 3 shares open',
            'M: up to 24.0 at 75 % (shares, h2); 2 of its 3 shares open',
            'Of the programs, 2 of 12 shares are open. With more than 5 this check is no pass:',
            'the computer is too uneven for it then, or a server is.'], 2))
        lines, many = share_cell.movement_lines({'m': cells['m']}, titles, [])
        self.assertEqual((len(lines), many), (len(share_cell.MOVES) + 1, 0))


if __name__ == '__main__':
    unittest.main()
