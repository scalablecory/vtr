"""tools/lint/moved_py.py, on files of a repository of the test's own.
Mutations: tools/tests/moved_py_mutations.json."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'lint'))
import moved_py  # noqa: E402

OLD = '''#!/usr/bin/env python3
"""A file."""
import os

# How many.
MANY = 3


# What it does.
@cached
def one():
    return os.sep


class Two:
    def go(self):
        return 2


if MANY > 2:
    print(one())
'''
REST = '''#!/usr/bin/env python3
"""A file."""
from new import MANY, one


class Two:
    def go(self):
        return 2


if MANY > 2:
    print(one())
'''
NEW = '''"""Its half."""
import os

# How many.
MANY = 3


# What it does.
@cached
def one():
    return os.sep
'''


class Moved(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.root = Path(there.name).resolve()
        (self.root / 'old.py').write_text(OLD)
        for words in (['init', '-q'], ['add', '-A'],
                      ['-c', 'user.name=t', '-c', 'user.email=t@t', 'commit', '-q', '-m', 'x']):
            subprocess.run(['git', *words], cwd=self.root, check=True)

    def told(self, rest=REST, new=NEW, *more):
        for name, text in (('old.py', rest), ('new.py', new)):
            (self.root / name).unlink(missing_ok=True)
            if text is not None:
                (self.root / name).write_text(text)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = moved_py.main(['old.py', 'new.py', *more], root=str(self.root))
        return status, out.getvalue().splitlines()

    def test_a_pure_move_passes(self):
        self.assertEqual(self.told(), (0, [
            '[ok] moved_py old.py: 4 statements at HEAD, 4 now: nothing but their place changed']))
        self.assertEqual(self.told(None, OLD)[0], 0)  # a file that got another name
        # The first line of a program is no comment of what follows it.
        self.assertEqual(moved_py.statements('#!/bin/x\na = 1\n'), [('a', 'a = 1')])

    def test_each_difference_is_a_line(self):
        for rest, new, line in (
                (REST, NEW.replace('os.sep', "'/'"), 'changed: one, in new.py'),
                (REST, NEW.replace('@cached\n', '@other\n'), 'changed: one, in new.py'),
                (REST, NEW.replace('# How many.\n', ''), 'changed: MANY, in new.py'),
                (REST, NEW.replace('MANY = 3\n', ''), 'lost:    MANY'),
                (REST.replace('    print(one())\n', '    pass\n'), NEW,
                 'changed: `if MANY > 2:`, in old.py'),
                (REST, NEW + 'LESS = 1\n', 'new:     LESS, in new.py'),
                (REST + '# How many.\nMANY = 3\n', NEW,
                 'twice:   MANY, in old.py and new.py')):
            with self.subTest(line):
                status, lines = self.told(rest, new)
                self.assertEqual((status, lines[0].strip()), (1, line), lines)
                self.assertEqual(len(lines), 2)
                self.assertTrue(lines[1].endswith(': 1 differ'), lines)

    def test_what_cannot_be_read_is_no_answer(self):
        self.assertEqual(self.told(new=None)[0], 2)
        self.assertEqual(self.told(new='def (:\n')[0], 2)
        self.assertEqual(self.told(REST, NEW, '--base', 'nosuch')[0], 2)


if __name__ == '__main__':
    unittest.main()
