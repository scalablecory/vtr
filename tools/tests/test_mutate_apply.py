"""tools/mutate/apply.py: writing a mutant and restoring its file, through the command
line with a `--cmd` oracle and a private save directory (VTR_MUTATE_SAVE), so it never
touches a real run's originals."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mutate_tree  # noqa: E402

TOOL = Path(__file__).resolve().parents[1] / 'mutate.py'


class Bytecode(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name, 'repository')
        self.root.mkdir()
        self.tool = mutate_tree.make(self.root)
        self.env = dict(os.environ, VTR_MUTATE_SAVE=os.path.join(self.dir.name, 'save'))
        # A mutation run of these tests sets it for them: the tool must set it itself.
        self.env.pop('PYTHONDONTWRITEBYTECODE', None)

    def tearDown(self):
        self.dir.cleanup()

    def run_tool(self, *args):
        return subprocess.run([sys.executable, str(self.tool)] + list(args), cwd=self.root,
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


class Restore(unittest.TestCase):
    def test_a_signal_during_the_restore_waits_until_the_file_is_whole(self):
        # The tool's writer, stopped by SIGTERM between truncating the file and writing it.
        code = ('import os, signal, sys\n'
                'sys.path.insert(0, sys.argv[1])\n'
                'from mutate import apply\n'
                'class Stop(BaseException): pass\n'
                'def stop(*_): raise Stop\n'
                'signal.signal(signal.SIGTERM, stop)\n'
                'def write(path, data):\n'
                '    with open(path, "wb") as f:\n'
                '        if b"alpha" in data: signal.raise_signal(signal.SIGTERM)\n'
                '        f.write(data)\n'
                'apply.write_bytes = write\n'
                'tree = apply.Tree(sys.argv[2])\n'
                'try:\n'
                '    apply.with_mutant({"file": "f", "from": "alpha", "to": "omega"}, tree, len)\n'
                'except Stop:\n'
                '    print("stopped", open(os.path.join(sys.argv[2], "f")).read(),\n'
                '          os.listdir(tree.save))\n')
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'f').write_text('alpha')
            p = subprocess.run([sys.executable, '-c', code, str(TOOL.parent), d],
                               capture_output=True, text=True, timeout=60)
        self.assertEqual(p.stdout, 'stopped alpha []\n', p.stderr)


if __name__ == '__main__':
    unittest.main()
