"""tools/mutate/standing.py (`mutate.py --unproven`): which entries of all specs no recorded run
proves at the code as it is. A repository and a store of the test's own; the verdicts are recorded
as mutate.py does. Mutations: tools/tests/mutate_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
from ci.history import history  # noqa: E402
from ci.history import record  # noqa: E402
from ci.history import store  # noqa: E402
from mutate import cli  # noqa: E402
from mutate import standing  # noqa: E402

LAST = "this machine's record"


def entry(to, file='target.txt', **more):
    return dict({'file': file, 'from': 'alpha', 'to': to, 'cmd': 'grep -q alpha ' + file}, **more)


class Unproven(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name).resolve() / 'repo'
        self.root.mkdir()
        self.db = Path(d.name) / 'history.db'
        env = mock.patch.dict(os.environ, {'VTR_HISTORY_DB': str(self.db), 'VTR_HISTORY': '1'})
        env.start()
        self.addCleanup(env.stop)
        self.git('init', '-q')
        for name in ('target.txt', 'other.txt'):
            (self.root / name).write_text('alpha\n')
        self.spec('a', [entry('b'), entry('c'), entry('d'), entry('e')])
        self.git('add', '-A')
        self.git('commit', '-qm', 'x')

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args], check=True,
                       cwd=self.root, capture_output=True)

    def spec(self, name, entries):
        (self.root / (name + '_mutations.json')).write_text(json.dumps(entries))

    def ran(self, *verdicts, spec='a_mutations.json', preset='linux-gcc'):
        """Records {index: verdict} pairs, as a run at the tree as it is."""
        record._recorders.clear()
        entries = json.loads((self.root / spec).read_text())
        log = record.Mutations(str(self.root), preset, lambda m: history.entry_key(
            str(self.root), m, preset), lambda m: None)
        for index, verdict in verdicts:
            log.add(entries[index], spec, verdict, 1.0)

    def unproven(self, *args):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            status = cli.main('doc\n\nmore', ['--unproven', *args], str(self.root))
        self.assertEqual(status, 0, out.getvalue())
        return out.getvalue().splitlines()

    def test_each_entry_is_in_one_of_the_four_and_the_worst_come_first(self):
        self.ran((0, 'killed'), (1, 'survived'), (2, 'killed'))
        (self.root / 'target.txt').write_text('alpha and more\n')
        self.ran((2, 'killed'))
        lines = self.unproven('--spec', str(self.root / 'a_mutations.json'))
        self.assertEqual(lines[:3], ['a_mutations.json: 1: last verdict survived',
                                     'a_mutations.json: 3: no run',
                                     'a_mutations.json: 0: passed at other code'])
        self.assertRegex(lines[3], (
            r"^mutate: 1 whose last verdict was no pass; by %s of the last 0 hours \(since 20\S+ "
            r'\d\d:\d\d\), 3 of 4 entries have no verdict at this code: 1 without a run, 1 that '
            'passed at other code$') % LAST)
        self.assertEqual(len(lines), 4)

    def test_a_later_pass_ends_a_survivor_and_a_later_survivor_a_pass(self):
        self.ran((0, 'survived'), (1, 'killed'))
        self.ran((0, 'killed'), (1, 'invalid'))
        self.assertEqual(self.unproven('--spec', str(self.root / 'a_mutations.json'))[:2], [
            'a_mutations.json: 1: last verdict invalid', 'a_mutations.json: 2-3: no run'])

    def test_an_entry_that_moved_has_no_run(self):
        self.ran((0, 'killed'), (1, 'killed'), (2, 'killed'), (3, 'expected'))
        path = str(self.root / 'a_mutations.json')
        self.assertIn(', 0 of 4 entries', self.unproven('--spec', path)[0])
        self.spec('a', [entry('b'), entry('c', 'other.txt'), entry('d'), entry('e')])
        self.assertEqual(self.unproven('--spec', path)[0], 'a_mutations.json: 1: no run')

    def test_one_that_only_skipped_has_no_run(self):
        self.ran((0, 'skipped'))
        self.assertEqual(self.unproven('--spec', str(self.root / 'a_mutations.json'))[0],
                         'a_mutations.json: 0-3: no run')

    def test_an_entry_of_another_preset_is_looked_up_at_its_own(self):
        cross = {'file': 'target.txt', 'from': 'alpha', 'to': 'b', 'test': 't', 'preset': 'cross'}
        self.spec('b', [cross, {k: v for k, v in cross.items() if k != 'preset'}])
        self.ran((0, 'killed'), (1, 'survived'), spec='b_mutations.json')
        # Neither preset is configured here, so at which code cannot be told.
        self.assertEqual(self.unproven('--spec', str(self.root / 'b_mutations.json'))[:2], [
            'b_mutations.json: 1: last verdict survived',
            'b_mutations.json: 0: passed at other code'])

    def test_over_all_specs_only_what_did_not_pass_is_named_by_its_index(self):
        for k in range(standing.SHOWN + 1):
            self.spec('s%02d' % k, [entry('b%d' % k)])  # the same text would be one entry
        self.git('add', '-A')
        self.ran((0, 'survived'), (1, 'killed'))
        lines = self.unproven()
        self.assertEqual(lines[:3], [
            'a_mutations.json: 0: last verdict survived',
            'a_mutations.json: of 4 entries 2 without a run, 0 passed at other code',
            's00_mutations.json: of 1 entries 1 without a run, 0 passed at other code'])
        self.assertEqual(len(lines), 1 + standing.SHOWN + 2)
        self.assertIn('(2 more specs; ', lines[-2])
        self.assertIn(', 24 of 25 entries', lines[-1])

    def test_the_age_of_the_record_is_told_in_hours_and_from_three_days_on_in_days(self):
        for age, said in ((3599, '0 hours'), (7 * 3600, '7 hours'), (72 * 3600 - 1, '71 hours'),
                          (72 * 3600, '3 days'), (30 * 86400, '30 days')):
            self.assertIn('of the last %s (since ' % said, standing.reach(1.8e9, 1.8e9 + age))

    def test_without_a_record_it_says_so_and_a_broken_one_is_no_answer(self):
        self.assertIn(LAST + ', which has no run yet, 4 of 4', self.unproven()[-1])
        db = store.connect(str(self.db))
        db.execute('PRAGMA user_version=999')
        db.close()
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(cli.main('doc\n\nmore', ['--unproven'], str(self.root)), 2)
        self.assertIn('no record of runs to read', out.getvalue())

    def test_only_specs_that_exist_go_with_it(self):
        for args in (['--spec', 'nosuch.json'], ['--only', '1'], ['--list'], ['x.cpp']):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                cli.main('doc\n\nmore', ['--unproven', *args], str(self.root))


if __name__ == '__main__':
    unittest.main()
