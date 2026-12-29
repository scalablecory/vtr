"""tools/mutate/since.py: what changed since REV and what an entry's oracle is made of, in a
repository of the test's own; and `--since` on the command line, with and without `--spec`
(why an old entry is selected is test_mutate_reasons.py's)."""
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
reasons = load('reasons')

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

    def change(self, tables=None, **kw):
        return reasons.Change(self.root, since.changed_files('HEAD', self.root),
                              since.text_at('HEAD', self.root), tables or self.table,
                              lambda: since.tracked(self.root), **kw)

    def touched(self, m, tables=None):
        """Whether the entry has any reason, those that leave it out included."""
        return bool(self.change(tables).reasons(dict({'from': 'none', 'to': ''}, **m)))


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
        self.assertEqual(since.text_at('main', self.root)('lib/a/src/a.cpp'),
                         FILES['lib/a/src/a.cpp'])


class Touched(Repo):
    def test_the_entry_s_own_file(self):
        m = {'file': 'lib/a/src/a.cpp', 'test': 'a_test'}
        self.assertFalse(self.touched(m))
        self.write('lib/a/src/a.cpp', 'int a() { return 2; }\n')
        self.assertTrue(self.touched(m))

    def test_a_cmd_oracle_s_files_through_a_glob(self):
        m = {'file': 'tools/t.py', 'cmd': 'python3 -m unittest -q tools/tests/test_t*.py'}
        self.write('tools/tests/test_u.py', 'import unittest as changed\n')
        self.assertFalse(self.touched(m))
        self.write('tools/tests/test_t.py', 'import unittest as changed\n')
        self.assertTrue(self.touched(m))

    def test_a_test_s_own_sources_and_headers_beside_them(self):
        m = {'file': 'lib/a/src/a.cpp', 'test': 'a_test'}
        self.write('lib/a/tests/b_test.cpp', 'TEST_CASE("b2") {}\n')
        self.assertFalse(self.touched(m), "another test's source is not this oracle's")
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a2") {}\n')
        self.assertTrue(self.touched(m))
        self.git('commit', '-q', '-am', 'tests')
        self.write('lib/a/tests/model.hpp', '#define MODEL 2\n')
        self.assertTrue(self.touched(m))

    def test_a_test_it_cannot_map_falls_back_to_the_component_s_tests(self):
        m = {'file': 'lib/a/src/a.cpp', 'test': 'a_script'}
        self.write('tools/tests/test_t.py', 'import unittest as changed\n')
        self.assertFalse(self.touched(m))
        self.write('lib/a/tests/a_script.py', 'print(2)\n')
        self.assertTrue(self.touched(m))

    def touched_cmd(self, cmd):
        def tables(preset):
            return dict(self.table(preset), b_test=None, q_qemu=None)
        tables.dirs = lambda preset: {'a_test': 'lib/a/tests', 'a_script': 'lib/a/tests',
                                      'q_qemu': 'lib/q'}
        return self.touched({'file': 'tools/t.py', 'cmd': cmd}, tables)

    def test_a_check_py_test_command_is_its_tests_not_check_py(self):
        self.write('tools/check.py', 'print(1)\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'check.py')
        cmd = 'python3 tools/check.py test a_test -p linux-gcc'
        self.write('tools/check.py', 'print(2)\n')
        self.assertFalse(self.touched_cmd(cmd), 'tools/check.py is not the oracle')
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a2") {}\n')
        self.assertTrue(self.touched_cmd(cmd))

    def test_a_check_py_test_without_sources_is_its_cmake_directory(self):
        cmd = 'tools/check.py test -p kvm-x86_64 b_test,q_qemu'
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a2") {}\n')
        self.assertFalse(self.touched_cmd(cmd))
        # Every file of a script test's directory counts, a .cpp too (an image's source).
        self.write('lib/q/image.cpp', 'int main() {}\n')
        self.assertTrue(self.touched_cmd(cmd))

    def test_words_after_a_check_py_test_still_count(self):
        cmd = 'tools/check.py test a_test && python3 -m unittest tools/tests/test_t.py'
        self.write('tools/tests/test_t.py', 'import unittest as changed\n')
        self.assertTrue(self.touched_cmd(cmd))

    def test_check_py_test_words(self):
        calls, used = since.check_py_tests(
            ['python3', 'tools/check.py', 'test', '-p', 'qemu-riscv32', 'x_qemu,y', 'case',
             ';', 'tools/check.py', 'test', 'z', '--preset=kvm', '&&', 'echo', 'a/b'])
        self.assertEqual(calls, [(['x_qemu', 'y'], 'qemu-riscv32'), (['z'], 'kvm')])
        self.assertEqual(used, {1, 2, 3, 4, 5, 6, 8, 9, 10, 11})


class RunsTest(unittest.TestCase):
    """`--test NAME`: whether an entry's oracle is that test."""

    def test_a_test_entry_is_selected_by_any_of_its_tests(self):
        m = {'file': 'f', 'from': 'a', 'to': 'b', 'test': 'x_test,y_test'}
        self.assertTrue(since.runs_test(m, {'y_test'}))
        self.assertTrue(since.runs_test(m, {'z', 'x_test'}))
        self.assertFalse(since.runs_test(m, {'x'}))  # a name, not a part of one

    def test_a_cmd_entry_by_the_tests_check_py_runs_or_its_words(self):
        m = {'file': 'f', 'from': 'a', 'to': 'b',
             'cmd': 'tools/check.py test -p kvm x_qemu,y case && python3 -m unittest '
                    'tools/tests/test_t_*.py'}
        self.assertTrue(since.runs_test(m, {'x_qemu'}))
        self.assertTrue(since.runs_test(m, {'y'}))
        self.assertTrue(since.runs_test(m, {'tools/tests/test_t_a.py'}))  # the glob's file
        # check.py's own words (its options, a filter) are not tests.
        for name in ('kvm', 'case', '-p', 'tools/check.py', 'test', 'x'):
            self.assertFalse(since.runs_test(m, {name}), name)
        self.assertFalse(since.runs_test(dict(m, test='x'), {'x'}))  # a cmd's "test" is not


class Comments(Repo):
    """An oracle input changed only in its comments changes no verdict."""

    def test_without_comments_c_family(self):
        a = 'int f() {\n  return 1; // one\n}\n/* a\n block */\nconst char* s = "// kept";\n'
        b = '// a header comment\nint f() {\n\n  return 1;   /* one */\n}\nconst char* s = ' \
            '"// kept";\n'
        self.assertEqual(since.without_comments('x.hpp', a), since.without_comments('x.cpp', b))
        self.assertNotEqual(since.without_comments('x.cpp', a),
                            since.without_comments('x.cpp', a.replace('// kept', '// k')))
        self.assertNotEqual(since.without_comments('x.cpp', a),
                            since.without_comments('x.cpp', a.replace('return 1', 'return 2')))
        self.assertIn("'/'", since.without_comments('x.c', "char c = '/'; // x\n"))

    def test_without_comments_python(self):
        a = 'def f():\n    return "# kept"  # one\n'
        b = '# head\n\ndef f():\n    # inside\n    return "# kept"\n'
        self.assertEqual(since.without_comments('t.py', a), since.without_comments('t.py', b))
        self.assertNotEqual(since.without_comments('t.py', a),
                            since.without_comments('t.py', a.replace('# kept', '# k')))
        self.assertIsNone(since.without_comments('t.py', 'def f(:\n  "unterminated\n'))
        self.assertIsNone(since.without_comments('CMakeLists.txt', '# x\n'))

    def test_a_change_is_the_files_whose_code_changed(self):
        # A Python file that does not tokenize, before and after: every change counts.
        self.write('tools/broken.py', 'x = """unterminated\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'broken')
        self.write('tools/broken.py', 'x = """unterminated\ny = 2\n')
        self.write('tools/tests/test_t.py', 'import unittest  # changed\n')
        self.write('lib/a/tests/model.hpp', '// a changed model\n')
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a2") {}\n')
        self.write('lib/a/CMakeLists.txt', 'project(a)  # changed\n')
        self.write('lib/a/tests/new.hpp', '// new\n')
        os.remove(os.path.join(self.root, 'lib/a/tests/b_test.cpp'))
        self.write('lib/a/README.md', '# a\n')
        code = {'lib/a/tests/a_test.cpp', 'lib/a/CMakeLists.txt', 'lib/a/tests/new.hpp',
                'lib/a/tests/b_test.cpp', 'tools/broken.py'}
        self.assertEqual(self.change().code, code)
        self.assertEqual(self.change(ignore_added=True).code, code - {'lib/a/tests/new.hpp'})


class WithTool(Repo):
    """The repository has a copy of the tool. Here, not in the checkout: a mutant that lets --since
    run where it should refuse would otherwise run the checkout's own specs (one left a mutant in
    tools/mutate/ when the test's timeout killed it)."""

    def setUp(self):
        super().setUp()
        Path(self.root, 'tools', 'mutate.py').write_text((TOOLS / 'mutate.py').read_text())
        Path(self.root, 'tools', 'size').mkdir()
        for f in ('cmake_tests.py', 'cmake_kept.py', 'merge_base.py', 'once.py',
                  'size/size_check.py'):
            Path(self.root, 'tools', f).write_text((TOOLS / f).read_text())
        shutil.copytree(TOOLS / 'mutate', Path(self.root, 'tools', 'mutate'),
                        ignore=shutil.ignore_patterns('__pycache__'))
        self.env = dict(os.environ, VTR_MUTATE_SAVE=os.path.join(self.root, 'save'))
        self.env.pop('PYTHONDONTWRITEBYTECODE', None)

    def run_tool(self, *args):
        return subprocess.run([sys.executable, 'tools/mutate.py'] + list(args),
                              cwd=self.root, env=self.env, capture_output=True, text=True,
                              timeout=60)


class EveryTrackedSpec(WithTool):
    """--since REV without --spec."""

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
        self.assertIn('one_mutations.json: 0 of 1 entries selected since HEAD\n', p.stdout)
        self.assertIn('0 of 0 killed\n', p.stdout)
        self.write('tools/t.py', 'X = 1\nY = 2\n')
        p = self.run_tool('--since', 'HEAD')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 1 of 1 entries selected since HEAD '
                      '(1 file scope)\n', p.stdout)
        self.assertNotIn('two_mutations.json', p.stdout)
        self.assertNotIn('run because of a changed oracle', p.stdout)
        self.assertIn('1 of 1 killed', p.stdout)

    def test_an_oracle_changed_only_in_comments_is_not_rerun(self):
        self.write('one_mutations.json', json.dumps([
            {'file': 'lib/a/src/a.cpp', 'from': 'return 1', 'to': 'return 0',
             'cmd': 'grep -q "return 1" lib/a/src/a.cpp tools/t.py', 'why': 'a is one'}]))
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'specs')
        self.write('tools/t.py', 'X = 1  # a comment\n')
        p = self.run_tool('--since', 'HEAD')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertNotIn('one_mutations.json', p.stdout)
        self.write('tools/t.py', 'X = 2\n')
        p = self.run_tool('--since', 'HEAD', '--estimate')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 1 of 1 entries selected since HEAD (1 program)\n',
                      p.stdout)
        self.assertIn('mutate: one_mutations.json: 1 entry (cmd 1), 1 oracle(s), ',
                      p.stdout)

    def test_what_is_left_out_is_counted_and_all_inputs_runs_it(self):
        kill = 'grep -q "return 1" lib/a/src/a.cpp lib/a/tests/a_test.cpp'
        self.write('lib/a/src/z.cpp', 'int z() { return 1; }\n')
        entries = [{'file': 'lib/a/src/a.cpp', 'from': 'return 1', 'to': 'return 0',
                    'cmd': kill, 'why': 'one'},
                   {'file': 'lib/a/src/z.cpp', 'from': 'return 1', 'to': 'return 0',
                    'cmd': 'grep -q "return 1" lib/a/src/z.cpp', 'why': 'z'}]
        self.write('one_mutations.json', json.dumps(entries))
        self.write('two_mutations.json', json.dumps(entries[1:]))
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'specs')
        self.write('lib/a/src/a.cpp', 'int b();\nint a() { return 1; }\n')
        p = self.run_tool('--since', 'HEAD', '-q')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 1 of 2 entries selected since HEAD (1 file scope)\n'
                      'mutate: one_mutations.json: 1 left out (1 elsewhere); --all-inputs runs '
                      'those elsewhere\n', p.stdout)
        self.assertNotIn('two_mutations.json', p.stdout)  # selects nothing: only counted
        self.assertIn('mutate: in all: 2 left out (2 elsewhere); --all-inputs', p.stdout)
        self.assertTrue(p.stdout.endswith('\nmutate: 1 of 1 killed; 2 left out\n'), p.stdout)
        p = self.run_tool('--since', 'HEAD', '--all-inputs', '-q')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 2 of 2 entries selected since HEAD (1 file scope, '
                      '1 elsewhere)\n', p.stdout)
        self.assertIn('mutate: 2 of these 3 entries run because of a changed oracle or build, '
                      'not a change to the entry or the code it mutates\n', p.stdout)
        self.assertTrue(p.stdout.endswith('\nmutate: 3 of 3 killed\n'), p.stdout)
        p = self.run_tool('--spec', 'one_mutations.json', '--all-inputs')
        self.assertEqual(p.returncode, 2)
        self.assertIn('--all-inputs goes with --since', p.stderr)

    def test_a_check_py_test_entry_follows_its_test_s_cmake_directory(self):
        self.write('CMakePresets.json', json.dumps({'configurePresets': [{'name': 'linux-gcc'}]}))
        self.write('CMakeLists.txt', 'add_subdirectory(lib/q)\n')
        self.write('lib/q/CMakeLists.txt', 'add_test(NAME q_qemu COMMAND python3 run.py)\n')
        self.write('lib/q/image.cpp', 'int main() {}\n')
        self.write('one_mutations.json', json.dumps([
            {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 0',
             'cmd': 'python3 tools/check.py test q_qemu', 'why': 'q'}]))
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'specs')
        self.write('tools/check.py', 'print(2)\n')
        p = self.run_tool('--since', 'HEAD', '--list')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertNotIn('one_mutations.json', p.stdout, 'tools/check.py is not the oracle')
        self.write('lib/q/image.cpp', 'int main() { return 1; }\n')
        p = self.run_tool('--since', 'HEAD', '--list')
        self.assertIn('one_mutations.json: 1 of 1 entries selected since HEAD (1 program)\n',
                      p.stdout)

    def specs_committed(self):
        kill = 'grep -q "return 1" lib/a/src/a.cpp lib/a/tests/*.cpp'
        self.write('one_mutations.json', json.dumps([
            {'file': 'lib/a/src/a.cpp', 'from': 'return 1', 'to': 'return 0', 'cmd': kill,
             'why': 'one'}]))
        self.write('two_mutations.json', json.dumps([
            {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 0',
             'cmd': 'grep -q "X = 1" tools/t.py', 'why': 'two'}]))
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'specs')

    def test_the_list_says_why_each_entry_runs_and_reason_selects_by_it(self):
        self.specs_committed()
        self.write('two_mutations.json', json.dumps([
            {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 0', 'why': why,
             'cmd': 'grep -q "X = 1" tools/t.py lib/a/src/a.cpp'} for why in ('two', 'new')]))
        self.write('lib/a/src/a.cpp', 'int a() { return 1 + 0; }\n')
        self.write('lib/a/tests/a_test.cpp', 'struct s c;\n')
        p = self.run_tool('--since', 'HEAD', '--list')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        lines = [l for l in p.stdout.splitlines() if ' because: ' in l]
        self.assertEqual([(l.split()[0], l.split(' because: ')[1]) for l in lines], [
            ('one_mutations.json#0', 'function, case (lib/a/tests/a_test.cpp), '
             'helper (lib/a/tests/a_test.cpp)'),
            ('two_mutations.json#0', 'entry'), ('two_mutations.json#1', 'entry')])
        for asked, one, two in (('function,case', '0', None), ('entry', None, '0-1'),
                                ('helper', '0', None), ('program', None, None)):
            p = self.run_tool('--since', 'HEAD', '--reason', asked, '--indices')
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
            for name, got in (('one', one), ('two', two)):
                shown = [l for l in p.stdout.splitlines() if l.startswith(name + '_mut')]
                self.assertEqual(shown, ['%s_mutations.json: %s' % (name, got)] if got else [])
        p = self.run_tool('--since', 'HEAD', '--reason', 'entry', '--estimate')
        self.assertIn('mutate: in all: 1 left out (1 function); --reason asks for others\n',
                      p.stdout)
        for wrong, said in ((['--since', 'HEAD', '--reason', 'entry,code'], "'code' is none of"),
                            (['--since', 'HEAD', '--reason', ''], 'is none of: entry, function'),
                            (['--only', 'new', '--reason', 'entry'], 'goes with --since')):
            p = self.run_tool(*wrong)
            self.assertEqual(p.returncode, 2)
            self.assertIn(said, p.stderr)
        self.assertNotIn('because', self.run_tool('--only', 'new', '--list').stdout)

    def test_ignore_added_skips_an_oracle_that_only_gained_a_file(self):
        self.specs_committed()
        self.write('lib/a/tests/c_test.cpp', 'struct s c;\n')  # untracked; an object
        p = self.run_tool('--since', 'HEAD', '--indices')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 0\n', p.stdout)
        p = self.run_tool('--since', 'HEAD', '--ignore-added', '--indices')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertNotIn('one_mutations.json', p.stdout)
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'c')  # committed since HEAD~1: still added
        p = self.run_tool('--since', 'HEAD~1', '--ignore-added', '--indices')
        self.assertNotIn('one_mutations.json', p.stdout)
        self.write('lib/a/tests/a_test.cpp', 'TEST_CASE("a2") {}\n')  # a changed one counts
        p = self.run_tool('--since', 'HEAD~1', '--ignore-added', '--indices')
        self.assertIn('one_mutations.json: 0\n', p.stdout)
        self.assertEqual(self.run_tool('--ignore-added', '--spec', 'one_mutations.json',
                                       '--list').returncode, 2)

    def test_since_over_several_specs_prints_a_summary_line_per_spec(self):
        self.specs_committed()
        self.write('lib/a/src/a.cpp', 'int a() { return 1 + 0; }\n')
        self.write('tools/t.py', 'X = 1\nY = 2\n')
        p = self.run_tool('--since', 'HEAD', '-q')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('\nmutate: one_mutations.json: 1 of 1 killed\n', p.stdout)
        self.assertIn('\nmutate: two_mutations.json: 1 of 1 killed\n', p.stdout)
        self.assertTrue(p.stdout.endswith('\nmutate: 2 of 2 killed\n'), p.stdout)

    def test_only_new_runs_the_entries_head_lacks(self):
        self.specs_committed()
        spec = json.loads(Path(self.root, 'one_mutations.json').read_text())
        spec += [dict(spec[0], why='new one'), dict(spec[0], why='new two')]
        self.write('one_mutations.json', json.dumps(spec))
        self.write('two_mutations.json', json.dumps(
            json.loads(Path(self.root, 'two_mutations.json').read_text())
            + [{'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 3',
                'cmd': 'grep -q "X = 1" tools/t.py', 'why': 'new three'}]))
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'new', '--indices')
        self.assertIn('one_mutations.json: 1-2\n', p.stdout)
        p = self.run_tool('--spec', 'one_mutations.json', '--only', '0,new', '--indices')
        self.assertIn('one_mutations.json: 0-2\n', p.stdout)
        p = self.run_tool('--spec', 'one_mutations.json,two_mutations.json', '--only', 'new',
                          '-q')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('mutate: one_mutations.json: 2 of 2 killed\n', p.stdout)
        self.assertIn('mutate: two_mutations.json: 1 of 1 killed\n', p.stdout)
        p = self.run_tool('--spec', 'one_mutations.json,two_mutations.json', '--only', '0')
        self.assertEqual(p.returncode, 2)

    def test_only_branch_runs_the_entries_added_since_the_branch_left_main(self):
        self.git('checkout', '-q', '-b', 'work')
        self.specs_committed()  # on the branch: one entry in each spec
        spec = json.loads(Path(self.root, 'one_mutations.json').read_text())
        self.write('one_mutations.json', json.dumps(spec + [dict(spec[0], why='new one')]))
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'new', '--indices')
        self.assertIn('one_mutations.json: 1\n', p.stdout)
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'branch', '--indices')
        self.assertIn('one_mutations.json: 0-1\n', p.stdout)
        self.git('commit', '-q', '-am', 'one more')
        # main moving on leaves the branch's base where it was.
        self.git('checkout', '-q', 'main')
        self.write('tools/u.py', 'U = 1\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'main moves on')
        self.git('checkout', '-q', 'work')
        p = self.run_tool('--spec', 'one_mutations.json,two_mutations.json', '--only',
                          'branch', '--match', 'new one', '--indices')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('one_mutations.json: 1\n', p.stdout)
        self.assertIn('two_mutations.json: none\n', p.stdout)
        p = self.run_tool('--spec', 'two_mutations.json', '--only', 'branch', '-q')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertTrue(p.stdout.endswith('\nmutate: 1 of 1 killed\n'), p.stdout)

    def test_only_new_or_branch_without_a_spec_selects_from_every_tracked_one(self):
        self.specs_committed()
        self.git('checkout', '-q', '-b', 'work')
        spec = json.loads(Path(self.root, 'one_mutations.json').read_text())
        self.write('one_mutations.json', json.dumps(spec + [dict(spec[0], why='new one')]))
        p = self.run_tool('--only', 'new', '-q')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('mutate: one_mutations.json: 1 of 2 entries selected\n', p.stdout)
        self.assertNotIn('two_mutations.json', p.stdout)  # it selects nothing: silent
        self.assertTrue(p.stdout.endswith('\nmutate: 1 of 1 killed\n'), p.stdout)
        self.git('commit', '-q', '-am', 'one more')
        self.assertIn('one_mutations.json: 1\n',
                      self.run_tool('--only', 'branch', '--indices').stdout)
        self.assertNotIn('entries selected', self.run_tool('--only', 'new').stdout)
        for wrong in (['0'], ['new,0'], ['new', 'tools/t.py']):
            self.assertEqual(self.run_tool('--only', *wrong).returncode, 2, wrong)

    def test_only_new_selecting_nothing_names_only_branch_when_the_branch_added_some(self):
        self.git('checkout', '-q', '-b', 'work')
        self.specs_committed()
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'new', '--indices')
        self.assertIn('mutate: one_mutations.json: 0 of 1 entries selected (the branch has '
                      'committed 1 new entry: --only branch)\n', p.stdout)
        # An uncommitted entry that --match leaves out: new found one, so no hint.
        spec = json.loads(Path(self.root, 'one_mutations.json').read_text())
        self.write('one_mutations.json', json.dumps(spec + [dict(spec[0], why='new one')]))
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'new', '--match', 'none',
                          '--indices')
        self.assertIn('mutate: one_mutations.json: 0 of 2 entries selected\n', p.stdout)
        self.git('checkout', '-q', 'one_mutations.json')
        self.git('checkout', '-q', 'main')
        self.git('merge', '-q', 'work')
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'new', '--indices')
        self.assertIn('mutate: one_mutations.json: 0 of 1 entries selected\n', p.stdout)
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'branch', '--indices')
        self.assertIn('one_mutations.json: none\n', p.stdout)

    def test_only_branch_with_no_main_is_refused(self):
        self.specs_committed()
        self.git('branch', '-m', 'main', 'trunk')
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'branch', '--indices')
        self.assertEqual(p.returncode, 2)
        self.assertIn('--only branch: no merge base of main and HEAD', p.stderr)
        p = self.run_tool('--spec', 'one_mutations.json', '--only', 'new', '--indices')
        self.assertIn('mutate: one_mutations.json: 0 of 1 entries selected\n', p.stdout)

    def test_list_at_shows_the_spec_and_selection_as_rev_has_them(self):
        self.write('.gitignore', 'build/\n')
        self.specs_committed()
        old = self.git('rev-parse', 'HEAD')
        self.write('one_mutations.json', json.dumps([
            {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 9', 'cmd': 'true',
             'why': 'now first'}]))
        self.write('lib/a/src/a.cpp', 'int a() { return 1 + 0; }\n')
        self.git('commit', '-q', '-am', 'spec rewritten, a changed')
        p = self.run_tool('--spec', 'one_mutations.json', '--list', '--at', old)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('#0 lib/a/src/a.cpp: one  [grep', p.stdout)
        self.assertNotIn('now first', p.stdout)
        p = self.run_tool('--spec', 'one_mutations.json', '--list')
        self.assertIn('#0 tools/t.py: now first', p.stdout)
        # The selection too is REV's: a.cpp has not changed since HEAD~1 there.
        p = self.run_tool('--since', 'HEAD~1', '--indices')
        self.assertIn('one_mutations.json: 0\n', p.stdout)  # added since
        p = self.run_tool('--since', old, '--indices', '--at', old)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertNotIn('one_mutations.json', p.stdout)
        p = self.run_tool('--spec', 'three_mutations.json', '--list', '--at', old)
        self.assertEqual(p.returncode, 2)
        self.assertIn('three_mutations.json', p.stderr)
        p = self.run_tool('--spec', 'one_mutations.json', '--list', '--at', 'no-such-rev')
        self.assertEqual(p.returncode, 2)

    def test_check_spec_reads_a_review_patch_s_cases(self):
        self.write('CMakePresets.json', json.dumps({'configurePresets': [{'name': 'linux-gcc'}]}))
        self.write('CMakeLists.txt', 'add_executable(q_test lib/q_test.cpp)\n'
                   'add_test(NAME q_test COMMAND q_test)\n')
        self.write('lib/q_test.cpp', 'TEST_CASE("an old case") {}\n')
        self.write('plan/r.patch', '+++ b/lib/q_test.cpp\n+TEST_CASE("a review case") {}\n')
        e = {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 0', 'test': 'q_test',
             'filter': 'a review case'}
        self.write('plan/r-mutations.json', json.dumps([e]))
        p = self.run_tool('--check-spec', 'plan/r-mutations.json')
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn("'a review case' is in no TEST_CASE name of q_test", p.stdout)
        p = self.run_tool('--check-spec', 'plan/r-mutations.json', '--with-patch',
                          'plan/r.patch')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        p = self.run_tool('--spec', 'plan/r-mutations.json', '--check', '--with-patch',
                          'plan/r.patch')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.write('q_mutations.json', json.dumps([e]))  # a tracked spec, outside plan/
        self.git('add', 'q_mutations.json')
        p = self.run_tool('--check-spec', '--changed', 'HEAD')
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        p = self.run_tool('--check-spec', '--changed', 'HEAD', '--with-patch', 'plan/r.patch')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('1 spec(s) changed since HEAD', p.stdout)
        self.write('plan/r-mutations.json', json.dumps([dict(e, needs_patch=True)]))
        p = self.run_tool('--check-spec', 'plan/r-mutations.json')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)

    def test_check_spec_changed_checks_the_specs_a_branch_touched(self):
        self.write('one_mutations.json', json.dumps([
            {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 0', 'cmd': 'true'}]))
        self.write('two_mutations.json', json.dumps([
            {'file': 'lib/a/src/a.cpp', 'from': 'return 1', 'to': 'return 0', 'cmd': 'true'}]))
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'specs')
        self.git('checkout', '-q', '-b', 'work')
        p = self.run_tool('--check-spec', '--changed')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('0 spec(s) changed since main', p.stdout)
        # A file an entry quotes changed, committed on the branch: its spec is checked, and
        # its stale entry fails; the other spec is not read.
        self.write('lib/a/src/a.cpp', 'int a() { return 2; }\n')
        self.git('commit', '-q', '-am', 'a changes')
        p = self.run_tool('--check-spec', '--changed')
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn('1 spec(s) changed since main', p.stdout)
        self.assertIn('[STALE] two_mutations.json#0', p.stdout)
        self.assertNotIn('one_mutations', p.stdout)
        # A changed spec, uncommitted, against another base.
        self.write('one_mutations.json', json.dumps([
            {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 2', 'cmd': 'true'}]))
        p = self.run_tool('--check-spec', '--changed', 'HEAD')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('1 spec(s) changed since HEAD', p.stdout)
        self.assertIn('1 spec(s), 1 entries, 0 problem(s)', p.stdout)
        p = self.run_tool('--check-spec', '--changed', 'no-such-rev')
        self.assertEqual(p.returncode, 2)

    def test_check_spec_changed_checks_the_specs_whose_test_or_case_may_have_gone(self):
        """The spec quotes tools/t.py, which no change here touches."""
        def spec(path, **names):
            self.write(path, json.dumps([
                {'file': 'tools/t.py', 'from': 'X = 1', 'to': 'X = 0', **names}]))
        case = 'lib/new/tests/q_test.cpp'
        self.write(case, 'TEST_CASE("a long name, "\n          "in two") {}\nint x;\n')
        self.write('lib/new/CMakeLists.txt', 'vtr_test(NAME q_test SOURCES tests/q_test.cpp)\n')
        spec('case_mutations.json', test='other', filter='name, in two')
        spec('test_mutations.json', test='q_test')
        spec('lib/new/tests/mutations.json', cmd='true')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'specs')

        def checked():
            p = self.run_tool('--check-spec', '--changed', 'HEAD')
            self.git('checkout', '-q', '--', '.')
            return int(p.stdout.split(' spec(s) changed since ')[0].split()[-1])
        self.write(case, 'TEST_CASE("a long name, in " "two") {}\nint y;\n')
        self.assertEqual(checked(), 0)  # the same name, written another way
        self.write(case, 'TEST_CASE("a long name, in three") {}\nint x;\n')
        self.assertEqual(checked(), 1)
        Path(self.root, case).unlink()
        self.assertEqual(checked(), 1)
        self.write('lib/new/CMakeLists.txt', 'vtr_test(NAME r_test SOURCES tests/q_test.cpp)\n')
        self.assertEqual(checked(), 2)  # the one that names q_test, and the component's own


if __name__ == '__main__':
    unittest.main()
