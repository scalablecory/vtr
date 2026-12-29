"""tools/mutate/rename.py: `--rename-prefix OLD NEW` moves every entry's file and cmd path
under OLD to NEW, a dry run by default, in a repository of the test's own (the tool copied
into it: a run on the checkout would rewrite its specs)."""
import importlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME, imported by path under the package name vtr_mutate."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


rename = load('rename')


class Paths(unittest.TestCase):
    def test_a_file_under_the_prefix_moves(self):
        self.assertEqual(rename.renamed_path('libraries/io/x/src/a.cpp', 'libraries/io/x',
                                             'libraries/net/x'), 'libraries/net/x/src/a.cpp')
        self.assertEqual(rename.renamed_path('libraries/io/x', 'libraries/io/x', 'n'), 'n')
        self.assertIsNone(rename.renamed_path('libraries/io/xy/a.cpp', 'libraries/io/x', 'n'))
        self.assertIsNone(rename.renamed_path('a/libraries/io/x/a.cpp', 'libraries/io/x', 'n'))

    def test_a_cmd_s_paths_under_the_prefix_move_and_no_other_word(self):
        cmd = ('python3 lib/io/x/tests/t.py && ./lib/io/x/run.sh lib/io/x; '
               'grep -q lib/io/x_y lib/io/xy/a "lib/io/x/q r.txt" my/lib/io/x/b')
        self.assertEqual(rename.renamed_cmd(cmd, 'lib/io/x', 'lib/net/x'),
                         'python3 lib/net/x/tests/t.py && ./lib/net/x/run.sh lib/net/x; '
                         'grep -q lib/io/x_y lib/io/xy/a "lib/net/x/q r.txt" my/lib/io/x/b')

    def test_an_entry_outside_the_prefix_does_not_change(self):
        m = {'file': 'lib/a/a.cpp', 'cmd': 'true', 'from': 'lib/io/x', 'to': 'y'}
        self.assertIsNone(rename.renamed_entry(m, 'lib/io/x', 'lib/net/x'))
        self.assertIsNone(rename.renamed_entry(['not', 'an', 'entry'], 'lib/io/x', 'n'))

    def test_the_spec_keeps_its_layout(self):
        text = ('[\n {"file": "lib/io/x/a.cpp", "from": "1", "to": "2", "test": "x_test"},\n'
                ' {"file": "lib/b.cpp", "from": "1", "to": "2",\n'
                '  "cmd": "python3 lib/io/x/t.py"},\n'
                ' {"file": "lib/c.cpp", "from": "1", "to": "2", "cmd": "true"}\n]\n')
        got, changes = rename.rename_spec(text, 'lib/io/x', 'lib/net/x')
        self.assertEqual(got, text.replace('lib/io/x', 'lib/net/x'))
        self.assertEqual([i for i, _, _ in changes], [0, 1])


class CommandLine(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        shutil.copytree(TOOLS / 'mutate', Path(self.root, 'tools', 'mutate'),
                        ignore=shutil.ignore_patterns('__pycache__'))
        Path(self.root, 'tools', 'size').mkdir()
        for f in ('mutate.py', 'cmake_tests.py', 'cmake_kept.py', 'merge_base.py', 'once.py',
                  'size/size_check.py'):
            Path(self.root, 'tools', f).write_text((TOOLS / f).read_text())
        self.write('lib/net/x/src/a.cpp', 'int a = 1;\n')
        self.write('lib/net/x/tests/t.py', 'print(1)\n')
        self.spec = 'lib/net/x/tests/mutations.json'
        self.entries = [
            {'file': 'lib/io/x/src/a.cpp', 'from': 'a = 1', 'to': 'a = 2',
             'cmd': 'python3 lib/io/x/tests/t.py', 'why': 'w'},
            {'file': 'lib/net/x/src/a.cpp', 'from': 'int a', 'to': 'long a', 'cmd': 'true'}]
        self.write(self.spec, json.dumps(self.entries, indent=1) + '\n')
        self.write('other_mutations.json', '[]\n')
        subprocess.run(['git', 'init', '-q'], cwd=self.root, check=True)
        subprocess.run(['git', 'add', '-A'], cwd=self.root, check=True)
        self.env = dict(os.environ, VTR_MUTATE_SAVE=os.path.join(self.root, 'save'))
        self.env.pop('PYTHONDONTWRITEBYTECODE', None)

    def tearDown(self):
        self.dir.cleanup()

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def run_tool(self, *args):
        return subprocess.run([sys.executable, 'tools/mutate.py'] + list(args), cwd=self.root,
                              env=self.env, capture_output=True, text=True, timeout=60)

    def test_a_dry_run_lists_the_changes_and_writes_nothing(self):
        before = Path(self.root, self.spec).read_text()
        p = self.run_tool('--rename-prefix', 'lib/io/x/', 'lib/net/x')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('%s#0 file: lib/io/x/src/a.cpp -> lib/net/x/src/a.cpp' % self.spec,
                      p.stdout)
        self.assertIn('%s#0 cmd: python3 lib/io/x/tests/t.py -> python3 '
                      'lib/net/x/tests/t.py' % self.spec, p.stdout)
        self.assertIn('lib/io/x -> lib/net/x: 1 entry in 1 spec(s), 2 field(s) (dry run',
                      p.stdout)
        self.assertEqual(Path(self.root, self.spec).read_text(), before)

    def test_write_rewrites_and_checks_the_specs(self):
        p = self.run_tool('--rename-prefix', 'lib/io/x', 'lib/net/x', '--write')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('1 spec(s), 2 entries, 0 problem(s)', p.stdout)
        got = json.loads(Path(self.root, self.spec).read_text())
        self.assertEqual(got[0]['file'], 'lib/net/x/src/a.cpp')
        self.assertEqual(got[0]['cmd'], 'python3 lib/net/x/tests/t.py')
        self.assertEqual(got[1], self.entries[1])
        self.assertEqual(Path(self.root, 'other_mutations.json').read_text(), '[]\n')
        # Nothing left under the old prefix: a second run changes nothing.
        p = self.run_tool('--rename-prefix', 'lib/io/x', 'lib/net/x', '--write')
        self.assertIn(': 0 entries in 0 spec(s), 0 field(s)\n', p.stdout)

    def test_spec_limits_the_specs(self):
        p = self.run_tool('--rename-prefix', 'lib/io/x', 'lib/net/x', '--spec',
                          'other_mutations.json')
        self.assertIn(': 0 entries in 0 spec(s)', p.stdout)

    def test_refusals(self):
        self.assertEqual(self.run_tool('--rename-prefix', 'a', 'a/').returncode, 2)
        self.assertEqual(self.run_tool('--rename-prefix', '.', 'a').returncode, 2)
        p = self.run_tool('--write')
        self.assertEqual(p.returncode, 2)
        self.assertIn('--write goes with --rename-prefix', p.stderr)


if __name__ == '__main__':
    unittest.main()
