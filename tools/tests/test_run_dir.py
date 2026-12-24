"""tools/netns/run_dir.py: a test's temporary directory goes with its process, a killed one's
with the next. Mutations: tools/tests/run_dir_mutations.json."""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import unittest

NETNS = Path(__file__).resolve().parents[1] / 'netns'
MAKER = '''
import os, signal, sys
sys.path.insert(0, sys.argv[1])
import run_dir
path = run_dir.make('t', root=sys.argv[2], base=sys.argv[3])
open(os.path.join(path, 'log'), 'w').close()
if 'fork' in sys.argv[4]:
    child = os.fork()
    if not child:
        sys.exit(0)  # runs what atexit holds, as the maker does later
    os.waitpid(child, 0)
print(path if os.path.exists(path) else 'gone', flush=True)
if 'stay' in sys.argv[4]:
    sys.stdin.read()
if 'fail' in sys.argv[4]:
    sys.exit('failed')
'''


class RunDir(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)

    def start(self, how='', root='/one'):
        """(a process that made a directory, the directory)"""
        p = subprocess.Popen([sys.executable, '-c', MAKER, str(NETNS), root, str(self.base), how],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, text=True)
        self.addCleanup(p.communicate)
        self.addCleanup(p.kill)
        return p, p.stdout.readline().strip()

    def left(self):
        return {str(p) for p in self.base.iterdir()}

    def killed(self, root='/one'):
        p, path = self.start('stay', root)
        p.send_signal(signal.SIGKILL)
        p.wait()
        self.assertIn(path, self.left())
        return path

    def test_it_goes_with_its_process_passed_or_failed(self):
        for how in ('', 'fail'):
            p, path = self.start(how)
            self.assertRegex(path, r'/vtr-t-\w+$')
            self.assertEqual(p.wait(), 1 if how else 0)
            self.assertEqual(self.left(), set())

    def test_a_killed_process_s_goes_with_the_next_of_its_checkout(self):
        mine, other = self.killed(), self.killed('/one-more')
        (self.base / 'vtr-t-unowned').mkdir()
        p, path = self.start('stay')
        self.assertEqual(self.left(), {other, path, str(self.base / 'vtr-t-unowned')})
        self.assertNotEqual(path, mine)
        self.assertIsNone(p.poll())

    def test_one_in_use_stays(self):
        first, second = self.start('stay')[1], self.start('stay')[1]
        self.assertEqual(self.left(), {first, second})

    def test_a_forked_child_s_end_deletes_nothing(self):
        path = self.start('fork stay')[1]
        self.assertNotEqual(path, 'gone')
        self.assertTrue(os.path.exists(path + '/log'))


if __name__ == '__main__':
    unittest.main()
