"""tools/mutate/since.py: `--since REV` selects the entries added since REV and the old
entries whose mutated file or oracle changed since then, in a repository of the test's
own; and `--since` without `--spec` runs over every tracked spec."""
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
    """tools/mutate/NAME, imported by path under the package name vtr_mutate (a plain
    `mutate` could be another tool's module in one discover run)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


since = load('since')

FILES = {
    'lib/a/CMakeLists.txt': 'project(a)\n',
    'lib/a/src/a.cpp': 'int a() { return 1; }\n',
    'lib/a/tests/a_test.cpp': 'TEST_CASE("a") {}\n',
    'lib/a/tests/b_test.cpp': 'TEST_CASE("b") {}\n',
    'lib/a/tests/model.hpp': '// a model\n',
    'lib/a/tests/a_script.py': 'print(1)\n',
    'tools/t.py': 'X = 1\n',
    'tools/tests/test_t.py': 'import unittest\n',
    'tools/tests/test_u.py': 'import unittest\n',
}


class Repo(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        self.git('init', '-q', '-b', 'main')
        for path, text in FILES.items():
            self.write(path, text)
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')

    def tearDown(self):
        self.dir.cleanup()

    def git(self, *args):
        return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                              cwd=self.root, capture_output=True, text=True,
                              check=True).stdout.strip()

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def table(self, preset):
        # a_test is built from a_test.cpp; a_script is a script (no sources).
        return {'a_test': [os.path.join(self.root, 'lib/a/tests/a_test.cpp')],
                'a_script': None}

    def touched(self, m):
        return since.touched(m, since.changed_files('HEAD', self.root), self.root,
                             self.table)


class Changed(Repo):
    def test_uncommitted_and_untracked_files_count(self):
        self.write('tools/t.py', 'X = 2\n')
        self.write('lib/a/tests/new.hpp', '\n')
        self.assertEqual(since.changed_files('HEAD', self.root),
                         {'tools/t.py', 'lib/a/tests/new.hpp'})

    def test_commits_rev_gained_after_the_branch_left_it_are_not_changes(self):
        self.git('checkout', '-q', '-b', 'work')
        self.write('tools/t.py', 'X = 2\n')
        self.git('commit', '-q', '-am', 'work')
        self.git('checkout', '-q', 'main')
        self.write('lib/a/src/a.cpp', 'int a() { return 2; }\n')
        self.git('commit', '-q', '-am', 'main moves on')
        self.git('checkout', '-q', 'work')
        self.assertEqual(since.changed_files('main', self.root), {'tools/t.py'})


class Touched(Repo):
    def test_the_entry_s_own_file(self):
        m = {'file': 'lib/a/src/a.cpp', 'test': 'a_test'}
        self.assertFalse(self.touched(m))
        self.write('lib/a/src/a.cpp', 'int a() { return 2; }\n')
        self.assertTrue(self.touched(m))

    def test_a_cmd_oracle_s_files_through_a_glob(self):
        m = {'file': 'tools/t.py', 'cmd': 'python3 -m unittest -q tools/tests/test_t*.py'}
        self.write('tools/tests/test_u.py', 'import unittest  # changed\n')
        self.assertFalse(self.touched(m))
        self.write('tools/tests/test_t.py', 'import unittest  # changed\n')
        self.assertTrue(self.touched(m))

    def test_a_test_s_own_sources_and_headers_beside_them(self):
        m = {'file': 'lib/a/src/a.cpp', 'test': 'a_test'}
        self.write('lib/a/tests/b_test.cpp', 'TEST_CASE("b2") {}\n')
        self.assertFalse(self.touched(m), "another test's source is not this oracle's")
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a2") {}\n')
        self.assertTrue(self.touched(m))
        self.git('commit', '-q', '-am', 'tests')
        self.write('lib/a/tests/model.hpp', '// a changed model\n')
        self.assertTrue(self.touched(m))

    def test_a_test_it_cannot_map_falls_back_to_the_component_s_tests(self):
        m = {'file': 'lib/a/src/a.cpp', 'test': 'a_script'}
        self.write('tools/tests/test_t.py', 'import unittest  # changed\n')
        self.assertFalse(self.touched(m))
        self.write('lib/a/tests/a_script.py', 'print(2)\n')
        self.assertTrue(self.touched(m))


class Select(Repo):
    def test_added_entries_and_old_entries_touched(self):
        old = [{'file': 'tools/t.py', 'from': 'X', 'to': 'Y', 'cmd': 'true'},
               {'file': 'lib/a/src/a.cpp', 'from': '1', 'to': '2', 'test': 'a_test'}]
        self.write('m.json', json.dumps(old))
        self.git('add', 'm.json')
        self.git('commit', '-q', '-m', 'spec')
        new = {'file': 'tools/t.py', 'from': '1', 'to': '0', 'cmd': 'true'}
        self.write('lib/a/src/a.cpp', 'int a() { return 1; }  // changed\n')
        spec = os.path.join(self.root, 'm.json')
        self.assertEqual(
            since.select_since(spec, old + [new], 'HEAD', self.root, self.table,
                               since.changed_files('HEAD', self.root)),
            ([new], [old[1]]))


class EveryTrackedSpec(Repo):
    """--since REV without --spec, with the tool copied into the repository."""

    """Here, not in the checkout: a mutant that lets --since run where it should refuse
    would otherwise run the checkout's own specs (one left a mutant in tools/mutate/ when
    the test's timeout killed it)."""

    def setUp(self):
        super().setUp()
        Path(self.root, 'tools', 'mutate.py').write_text((TOOLS / 'mutate.py').read_text())
        Path(self.root, 'tools', 'cmake_tests.py').write_text(
            (TOOLS / 'cmake_tests.py').read_text())
        shutil.copytree(TOOLS / 'mutate', Path(self.root, 'tools', 'mutate'),
                        ignore=shutil.ignore_patterns('__pycache__'))
        self.env = dict(os.environ, VTR_MUTATE_SAVE=os.path.join(self.root, 'save'))
        self.env.pop('PYTHONDONTWRITEBYTECODE', None)

    def run_tool(self, *args):
        return subprocess.run([sys.executable, 'tools/mutate.py'] + list(args),
                              cwd=self.root, env=self.env, capture_output=True, text=True,
                              timeout=60)

    def test_a_single_mutation_is_refused(self):
        p = self.run_tool('tools/t.py', '--from', 'X', '--to', 'Y', '--cmd', 'true',
                          '--since', 'HEAD')
        self.assertEqual(p.returncode, 2)
        self.assertIn('--since selects entries of specs', p.stderr)

    def test_runs_the_selected_entries_of_every_tracked_spec(self):
        self.write('one_mutations.json', json.dumps([
            {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 0',
             'cmd': 'grep -q "X = 1" tools/t.py', 'why': 'x is one'}]))
        self.write('two_mutations.json', json.dumps([
            {'file': 'lib/a/src/a.cpp', 'from': 'return 1', 'to': 'return 0',
             'cmd': 'grep -q "return 1" lib/a/src/a.cpp', 'why': 'a is one'}]))
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'specs')
        # Committed entries on unchanged files: nothing to run.
        p = self.run_tool('--spec', 'one_mutations.json', '--since', 'HEAD')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 0 entries since HEAD (0 added, 0 whose',
                      p.stdout)
        self.assertIn('0 of 0 killed', p.stdout)
        self.write('tools/t.py', 'X = 1  # changed\n')
        p = self.run_tool('--since', 'HEAD')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 1 entry since HEAD (0 added, 1 whose file or '
                      'oracle changed)', p.stdout)
        self.assertNotIn('two_mutations.json', p.stdout)
        self.assertIn('1 of 1 killed', p.stdout)


if __name__ == '__main__':
    unittest.main()
