#!/usr/bin/env python3
"""Tests of curves_tool.py on the built site, whose folder is the one argument: against itself, and
against a copy in which the drawing was changed. Mutations: mutations.json."""
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import curves_tool

HERE = Path(__file__).resolve().parent
SITE = Path(sys.argv.pop()) if len(sys.argv) > 1 else curves_tool.BUILT


def tool(*args):
    run = subprocess.run([sys.executable, str(HERE / 'curves_tool.py'), *map(str, args)],
                         capture_output=True, text=True, check=False)
    return run.returncode, run.stdout


class Pictures(unittest.TestCase):
    def test_a_site_is_the_same_as_itself(self):
        status, text = tool('compare', SITE, SITE, '--quick')
        self.assertEqual(status, 0, text)
        self.assertRegex(text, r'^6 pictures, 0 of them other; of [1-9]\d* pixels 0 by more than 1,'
                         r' at most by 0, 0\.000000 on average\n$')

    def test_a_line_that_is_drawn_wider_is_found_in_every_picture(self):
        with tempfile.TemporaryDirectory() as folder:
            other = Path(folder) / 'vtr'
            shutil.copytree(SITE, other)
            style = other / 'contour.css'
            was = style.read_text(encoding='utf-8')
            now = was.replace('stroke-width: 5; opacity: 1;', 'stroke-width: 6; opacity: 1;')
            self.assertNotEqual(was, now)
            style.write_text(now, encoding='utf-8')
            status, text = tool('compare', SITE, other, '--quick')
        self.assertEqual(status, 1, text)
        *pictures, total = text.splitlines()
        self.assertRegex(total, r'^6 pictures, 6 of them other; ')
        self.assertEqual(len(pictures), 6)
        for each in pictures:
            self.assertRegex(each, r'^contour light 1 .*: [1-9]\d* of \d+ pixels other, [1-9]\d* '
                             r'by more than 1, at most \d+ at \d+, \d+: [\d,]+, now [\d,]+$')


class Times(unittest.TestCase):
    def test_each_step_is_timed_at_two_sizes_and_its_parts_are_named(self):
        status, text = tool('time', SITE, '--quick', '--parts')
        self.assertEqual(status, 0, text)
        steps = re.findall(r'^(\d+) x \d+, ([^:]+): [\d.]+ ms in script \(of 4; ', text, re.M)
        self.assertEqual([name for _, name in steps],
                         ['bass knob', 'bass knob, with movement', 'moving line'] * 2)
        self.assertAlmostEqual(int(steps[3][0]) / int(steps[0][0]), 2, delta=0.05)
        self.assertIn('all of Chart.set', text)


class Words(unittest.TestCase):
    def test_a_folder_that_is_no_site_is_refused(self):
        status, text = tool('compare', HERE, SITE)
        self.assertEqual(status, 2)
        self.assertRegex(text, r'\Acurves_tool: \S+ is no built site: it has no contour\.html\n\Z')

    def test_many_pictures_are_counted_and_not_printed(self):
        text = ''.join('picture %d\n' % i for i in range(23)) + 'the sum\n'
        status, lines = curves_tool.compared(text, False)
        self.assertEqual((status, lines[19:]), (1, ['picture 19', 'and 3 more (--all)', 'the sum']))
        self.assertEqual(len(curves_tool.compared(text, True)[1]), 24)


if __name__ == '__main__':
    if curves_tool.visit('curves_time.html', {'/vtr': SITE}, ['quick'], 60)[0] == 77:
        print('SKIP: no headless browser here')
        sys.exit(77)
    unittest.main()
