"""tools/once.py: an option that is given two values is refused, by check.py, footprint.py,
mutate.py, merge.py, probe.py and usage.py too. Mutations: tools/tests/once_mutations.json."""
import argparse
import contextlib
import io
from pathlib import Path
import sys
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TOOLS), str(TOOLS / 'footprint'), str(TOOLS / 'usage')]
import check  # noqa: E402
import footprint  # noqa: E402
import merge  # noqa: E402
import once  # noqa: E402
import probe  # noqa: E402
import usage  # noqa: E402
from mutate import cli  # noqa: E402


def refused(call):
    """What a usage error says; None when there is none."""
    err = io.StringIO()
    try:
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            call()
    except SystemExit as e:
        return err.getvalue() if e.code == 2 else None
    return None


class Once(unittest.TestCase):
    def setUp(self):
        self.ap = argparse.ArgumentParser()
        sub = self.ap.add_subparsers(dest='cmd')
        one = sub.add_parser('one')
        one.add_argument('-p', '--preset', metavar='PRESET[,PRESET]', default='d')
        one.add_argument('-n', type=int)
        one.add_argument('--two', nargs=2)
        one.add_argument('--also', action='append')
        one.add_argument('--on', action='store_true')
        one.add_argument('name', nargs='*')
        once.refuse_two(self.ap)

    def parse(self, *argv):
        return self.ap.parse_args(['one', *argv])

    def test_two_values_are_refused_and_the_way_for_several_is_said(self):
        said = refused(lambda: self.parse('-p', 'a', 'x', '--preset', 'b'))
        self.assertIn('--preset is given twice: a then b, and only one of them would count; '
                      'several go with commas: --preset a,b', said)
        said = refused(lambda: self.parse('-n', '1', '-n', '2'))
        self.assertIn('-n is given twice: 1 then 2', said)
        self.assertNotIn('commas', said)
        self.assertIn('--two is given twice: a b then a c', refused(
            lambda: self.parse('--two', 'a', 'b', '--two', 'a', 'c')))

    def test_what_is_no_mistake_passes_each_time(self):
        for _ in range(2):  # one parser, two commands
            for preset in 'ab':
                a = self.parse('-p', preset, '-p', preset, '--also', '1', '--also', '2', '--on',
                               '--on', 'x', 'y')
                self.assertEqual((a.preset, a.also, a.name), (preset, ['1', '2'], ['x', 'y']))
        self.assertEqual(self.parse().preset, 'd')
        self.assertEqual(self.parse('-p', 'a').preset, 'a')  # another value than the default

    def test_every_front_end_refuses_it(self):
        def of_check(*argv):
            with mock.patch.object(sys, 'argv', ['check.py', *argv]):
                check.main()
        p = ('-p', 'a', '-p', 'b')
        for call in (lambda: of_check('test', 'x', *p), lambda: of_check('build', 'x', *p),
                     lambda: of_check('gate', 'x', '--presets', 'a', '--presets', 'b'),
                     lambda: footprint.main(['diff', '--symbols', 'x', *p]),
                     lambda: merge.main(['tests', *p]),
                     lambda: probe.main(['x.cpp', *p]),
                     lambda: usage.main(['status', '--batch', 'a', '--batch', 'b']),
                     lambda: cli.parse_args('a\n\nb', ['f', 't', *p])):
            self.assertIn('is given twice: a then b', refused(call) or 'nothing')


if __name__ == '__main__':
    unittest.main()
