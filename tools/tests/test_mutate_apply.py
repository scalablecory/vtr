"""tools/mutate/apply.py: writing a mutant and restoring its file, through the command
line with a `--cmd` oracle and a private save directory (VTR_MUTATE_SAVE), so it never
touches a real run's originals."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / 'mutate.py'
ROOT = TOOL.parents[1]


class Bytecode(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.env = dict(os.environ, VTR_MUTATE_SAVE=os.path.join(self.dir.name, 'save'))
        # A mutation run of these tests sets it for them: the tool must set it itself.
        self.env.pop('PYTHONDONTWRITEBYTECODE', None)

    def tearDown(self):
        self.dir.cleanup()

    def run_tool(self, *args):
        return subprocess.run([sys.executable, str(TOOL)] + list(args), cwd=ROOT,
                              env=self.env, capture_output=True, text=True, timeout=60)

    def test_bytecode_is_neither_written_nor_left(self):
        mod = Path(self.dir.name, 'probe_mod.py')
        mod.write_text('X = 0\n')
        import py_compile
        # A bytecode file Python uses without looking at the source: the mutant is seen
        # only if the tool deletes it.
        cached = Path(py_compile.compile(
            str(mod), doraise=True,
            invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH))
        oracle = ('cd %s && test -n "$PYTHONDONTWRITEBYTECODE" && '
                  'python3 -c "import probe_mod, sys; sys.exit(probe_mod.X)"' % self.dir.name)
        self.assertTrue(cached.exists())
        p = self.run_tool(str(mod), '--from', 'X = 0', '--to', 'X = 1', '--cmd', oracle)
        self.assertIn('[killed]', p.stdout)
        self.assertIn('1 oracle(s), 0 fail', p.stdout)  # the variable was set
        self.assertFalse(list(Path(self.dir.name, '__pycache__').glob('probe_mod.*')))
        self.assertEqual(mod.read_text(), 'X = 0\n')


if __name__ == '__main__':
    unittest.main()
