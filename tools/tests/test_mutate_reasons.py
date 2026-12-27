"""tools/mutate/reasons.py, units.py and includes.py: which reasons a change gives an old
entry, in a small tree of the test's own (on this repository's history:
test_mutation_history.py)."""
import importlib
import importlib.util
import os
from pathlib import Path
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME under the package name vtr_mutate (test_mutate_since.py)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


reasons = load('reasons')
units = load('units')
includes = load('includes')

SOURCE = '''#include <x/x.hpp>
int one() {
  return 1;
}

int two() {
  return 2;
}
'''
TEST = '''#include "model.hpp"
namespace {
struct rig {
  int n = 0;
};
int helper() {
  return 3;
}
}
TEST_CASE("first: a") {
  CHECK(one());
}
TEST_CASE("second: b") {
  CHECK(helper());
}
'''
CMAKE = '''add_library(x src/x.cpp)
vtr_test(NAME x_test SOURCES tests/x_test.cpp LIBS x)
vtr_test(NAME y_test SOURCES tests/y_test.cpp LIBS x)
'''
PRESETS = '''{"configurePresets": [
  {"name": "base", "hidden": true, "cacheVariables": {"A": "1"}},
  {"name": "linux-gcc", "inherits": "base"},
  {"name": "other", "cacheVariables": {"A": "1"}}]}
'''
FILES = {
    'lib/x/CMakeLists.txt': CMAKE,
    'lib/x/include/x/x.hpp': '#include <y/y.hpp>\nint one();\n',
    'lib/x/src/x.cpp': SOURCE,
    'lib/x/src/more.cpp': 'int more() {\n  return 4;\n}\n',
    'lib/x/tests/x_test.cpp': TEST,
    'lib/x/tests/y_test.cpp': 'TEST_CASE("y") {\n}\n',
    'lib/x/tests/model.hpp': 'struct model {\n  int m;\n};\n',
    'lib/y/include/y/y.hpp': 'int y();\n',
    'lib/y/src/y.cpp': 'int y() {\n  return 5;\n}\n',
    'lib/z/include/z/z.hpp': 'int z();\n',
    'lib/z/src/z.cpp': 'int z() {\n  return 6;\n}\n',
    'CMakePresets.json': PRESETS,
    'CMakeLists.txt': 'add_subdirectory(lib/x)\n',
    'cmake/vtr.cmake': 'set(FLAGS -O2)\n',
}
ENTRY = {'file': 'lib/x/src/x.cpp', 'from': 'return 1', 'to': 'return 0', 'test': 'x_test'}


class Tables:
    """What spec.CtestTables gives: two tests of lib/x."""

    def __init__(self, root):
        self.root = root

    def __call__(self, preset):
        return {n + '_test': [os.path.join(self.root, 'lib/x/tests/%s_test.cpp' % n)]
                for n in 'xy'} | {'script': None, 'wrapper': None}

    def dirs(self, preset):
        return {'x_test': 'lib/x', 'y_test': 'lib/x', 'script': 'lib/z', 'wrapper': 'lib/w'}

    def targets(self, preset):
        return {'x_test': ('x_program',), 'wrapper': ('x_program',)}

    def target_sources(self, preset):
        return {'x_program': [os.path.join(self.root, 'lib/x/tests/x_test.cpp')]}


class Tree(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = d.name
        for path, text in FILES.items():
            self.write(path, text)

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def why(self, edits, entry=None, **kw):
        """The entry's reasons after `edits`, {path: new text, (old, new) to replace once,
        or None to delete}."""
        for path, edit in edits.items():
            if edit is None:
                os.remove(os.path.join(self.root, path))
                continue
            if isinstance(edit, tuple):
                self.assertEqual(FILES[path].count(edit[0]), 1, edit)
                edit = FILES[path].replace(*edit)
            self.write(path, edit)
        try:
            files = set(FILES) | {p for p, e in edits.items() if e is not None}
            return reasons.Change(self.root, set(edits), FILES.get, Tables(self.root),
                                  lambda: files, **kw).reasons({**ENTRY, **(entry or {})})
        finally:
            for path in edits:
                if path in FILES:
                    self.write(path, FILES[path])
                elif os.path.exists(os.path.join(self.root, path)):
                    os.remove(os.path.join(self.root, path))


class MutatedFile(Tree):
    F = 'lib/x/src/x.cpp'

    def test_the_function_of_the_quoted_text(self):
        self.assertEqual(self.why({self.F: ('  return 1;', '  one();\n  return 1;')}),
                         {'function'})

    def test_another_function_of_the_file(self):
        self.assertEqual(self.why({self.F: ('return 2', 'return 3')}), {'other function'})

    def test_code_outside_functions(self):
        self.assertEqual(self.why({self.F: ('int two', '#define A 1\nint two')}),
                         {'file scope'})
        self.assertEqual(self.why({self.F: ('#include <x/x.hpp>\n', '')}), {'file scope'})

    def test_a_quote_over_two_functions_belongs_to_both(self):
        e = {'from': '  return 1;\n}\n\nint two() {\n'}
        self.assertEqual(self.why({self.F: ('return 2', 'return 3')}, e), {'function'})

    def test_a_file_that_cannot_be_split_or_is_new_is_unknown(self):
        self.assertEqual(self.why({'lib/x/CMakeLists.txt': ('src/x.cpp', 'src/more.cpp')},
                                  {'file': 'lib/x/CMakeLists.txt', 'from': 'add_library',
                                   'cmd': 'true'}), {'unknown'})
        self.assertEqual(self.why({'lib/x/src/renamed.cpp': SOURCE},
                                  {'file': 'lib/x/src/renamed.cpp', 'cmd': 'true'}),
                         {'unknown'})

    def test_a_comment_or_a_document_is_no_reason(self):
        self.assertEqual(self.why({self.F: ('return 2;', 'return 2;  // two')}), set())
        self.assertEqual(self.why({'lib/x/README.md': 'x\n', 'lib/x/tests/mutations.json': '[]',
                                   'lib/x/CHANGELOG.md': 'x\n'}), set())


class TestFile(Tree):
    F = 'lib/x/tests/x_test.cpp'
    NEW = 'TEST_CASE("third: c") {\n}\n'

    def add(self, text, entry=None):
        return self.why({self.F: TEST + text}, entry)

    def test_a_changed_case_counts_when_the_filter_can_run_it(self):
        edit = {self.F: ('CHECK(one())', 'CHECK(!one())')}
        self.assertEqual(self.why(edit), {'case'})
        self.assertEqual(self.why(edit, {'filter': 'first'}), {'case'})
        self.assertEqual(self.why(edit, {'filter': 'second'}), {'other cases'})

    def test_a_removed_case_is_a_changed_one(self):
        self.assertEqual(self.why({self.F: TEST[:TEST.index('TEST_CASE("second')]}), {'case'})

    def test_new_cases_alone_only_kill_more(self):
        self.assertEqual(self.add(self.NEW), {'new cases'})
        self.assertEqual(self.add('struct fresh {\n  int a;\n  void f() {\n  }\n};\n'
                                  'constexpr int k =\n    3;\n' + self.NEW), {'new cases'})
        # A new type's function may have the name of an old one.
        self.assertEqual(self.add('struct fresh {\n  int helper();\n};\nint fresh::helper() {\n'
                                  '  return 1;\n}\n' + self.NEW), {'new cases'})

    def test_new_cases_may_kill_an_expected_survivor(self):
        self.assertEqual(self.add(self.NEW, {'expect': 'survives'}), {'new cases', 'survivor'})

    def test_a_new_case_that_the_filter_matches_runs(self):
        self.assertEqual(self.add(self.NEW, {'filter': 'third'}), {'case'})
        self.assertEqual(self.add(self.NEW, {'filter': 'first'}), {'new cases'})

    def test_an_addition_that_reaches_the_old_cases_is_a_helper_s(self):
        for text in ('counter all;\n', '#define CHECK(x)\n', 'template <> struct s<int> {\n};\n',
                     'int helper(int) {\n  return 1;\n}\n',
                     'void* operator new(std::size_t n) {\n  return take(n);\n}\n',
                     'struct now {\n  int a;\n} object;\n'):
            self.assertEqual(self.add(text + self.NEW), {'helper'}, text)

    def test_a_changed_helper_or_type(self):
        self.assertEqual(self.why({self.F: ('return 3', 'return 4')}), {'helper'})
        self.assertEqual(self.why({self.F: ('int n = 0', 'int n = 1')}), {'helper'})
        self.assertEqual(self.why({self.F: ('int n = 0;', 'int n = 0;\n  int k;')}),
                         {'helper'})  # a member of a type the old cases use
        for new in ('  int n = 1;\n', ''):  # beside a new case, too
            self.assertEqual(self.why({self.F: TEST.replace('  int n = 0;\n', new) + self.NEW}),
                             {'helper'}, new)

    def test_a_header_beside_the_test_counts_another_test_s_source_does_not(self):
        self.assertEqual(self.why({'lib/x/tests/model.hpp': ('int m', 'long m')}), {'helper'})
        self.assertEqual(self.why({'lib/x/tests/y_test.cpp': 'TEST_CASE("z") {\n}\n'}), set())

    def test_a_new_file_of_the_test(self):
        def new(text, entry=None):
            m = {'cmd': 'python3 t.py lib/x/tests/new_test.cpp', **(entry or {})}
            return self.why({'lib/x/tests/new_test.cpp': text}, m)
        self.assertEqual(new(self.NEW), {'new cases'})
        self.assertEqual(new(self.NEW, {'filter': 'third'}), {'new cases', 'case'})
        self.assertEqual(new('counter all;\n' + self.NEW), {'new cases', 'helper'})

    def test_ignore_added_is_about_new_files_only(self):
        self.assertEqual(self.why({'lib/x/tests/new.hpp': 'int n;\n'}), {'new cases'})
        self.assertEqual(self.why({'lib/x/tests/new.hpp': 'int n;\n'}, ignore_added=True), set())
        self.assertEqual(self.why({self.F: TEST + self.NEW}, ignore_added=True), {'new cases'})

    def test_a_python_test_s_k_option_is_a_filter(self):
        old = 'class A(T):\n    def test_a(self):\n        pass\n\n    def test_b(self):\n' \
              '        pass\n'
        FILES['tools/tests/test_p.py'] = old
        self.addCleanup(FILES.pop, 'tools/tests/test_p.py')
        cmd = 'python3 -m unittest tools/tests/test_p.py'
        changed = {'tools/tests/test_p.py': old.replace('pass', 'self.x()', 1)}
        self.assertEqual(self.why(changed, {'cmd': cmd}), {'case'})
        self.assertEqual(self.why(changed, {'cmd': cmd + ' -k test_a'}), {'case'})
        self.assertEqual(self.why(changed, {'cmd': cmd + ' -k A.test_b'}), {'other cases'})
        self.assertEqual(self.why(changed, {'cmd': cmd + " -k 'A.*_b'"}), {'case'})
        hook = {'tools/tests/test_p.py': old + '\n    def setUp(self):\n        pass\n'}
        self.assertEqual(self.why(hook, {'cmd': cmd}), {'helper'})
        self.assertEqual(self.why({'tools/tests/test_p.py': old + '('}, {'cmd': cmd}),
                         {'unknown'})


class Build(Tree):
    F = 'lib/x/CMakeLists.txt'

    def test_a_command_about_this_test_or_about_any(self):
        self.assertEqual(self.why({self.F: ('x_test.cpp LIBS x', 'x_test.cpp LIBS x y')}),
                         {'build'})
        self.assertEqual(self.why({self.F: ('y_test.cpp LIBS x', 'y_test.cpp LIBS x y')}), set())
        self.assertEqual(self.why({self.F: 'add_definitions(-DA)\n' + CMAKE}), {'build'})
        self.assertEqual(self.why({self.F: CMAKE + 'add_library(x2 a.cpp)\n'
                                   'target_link_libraries(x2 x)\n'}), set())
        self.assertEqual(self.why({self.F: CMAKE + 'target_link_libraries(x y)\n'}), {'build'})

    def test_a_target_that_runs_the_test_counts_as_the_test(self):
        self.assertEqual(self.why({self.F: CMAKE + 'add_executable(x_program a.cpp)\n'}),
                         {'build'})

    BLOCK = '''if(VTR_BUILD_TESTS AND TARGET x_test)
  set(n_flags -DN)
  list(APPEND n_flags -DM)
  foreach(n 0 1)
    if(n)
      add_test(NAME n_refused_${n} COMMAND cc ${n_flags})
    else()
      add_test(NAME n_plain COMMAND cc)
    endif()
    set_tests_properties(n_refused_${n} PROPERTIES TIMEOUT 60)
    set_property(TEST n_refused_${n} APPEND PROPERTY LABELS m)
  endforeach()
  vtr_uefi_image(NAME n_image SOURCES n.cpp)
endif()
'''
    IF = 'if(TARGET x)\n  vtr_test(NAME z_test SOURCES tests/z.cpp)\nendif()\n'

    def test_a_block_that_only_adds_tests_is_no_reason(self):
        tail = 'vtr_test(NAME last SOURCES l.cpp)\n'
        for old in (CMAKE, CMAKE + self.IF, CMAKE + self.IF + tail, self.IF + CMAKE):
            for at in {old.index(CMAKE), old.index(CMAKE) + len(CMAKE), len(old), 0}:
                # The second begins and ends as the block beside it.
                for block in (self.BLOCK, self.IF.replace('z', 'n')):
                    with self.subTest(at=at, old=old, block=block):
                        self.assertEqual(reasons.command_changes(*map(reasons.commands, (
                            old, old[:at] + block + old[at:]))) & {None, 'x_test'}, set())
        self.assertEqual(self.why({self.F: CMAKE + self.BLOCK}), set())

    def test_a_block_that_may_reach_an_old_test_is_the_build_s_reason(self):
        for new in (
                'if(A)\n' + CMAKE + 'endif()\n',  # around the old commands
                'if(A)\n' + CMAKE + 'else()\n  vtr_test(NAME n SOURCES n.cpp)\nendif()\n',
                CMAKE.replace('vtr_test(NAME x', 'foreach(n 0)\nendforeach()\nif(A)\n'
                              'vtr_test(NAME x') + 'endif()\n',
                CMAKE + 'if(A)\n  return()\nendif()\n',
                CMAKE + 'if(A)\n  find_package(P)\nendif()\n',
                CMAKE + 'include(more.cmake)\n',
                CMAKE + 'set(CMAKE_CXX_FLAGS -O0)\n',
                CMAKE + 'set(x_test 1)\n',
                CMAKE + 'list(GET n_list 0 x)\n',
                CMAKE + 'file(REMOVE a)\n',
                CMAKE + 'set_property(GLOBAL PROPERTY N 1)\n',
                CMAKE + 'set_property(TEST x_test PROPERTY LABELS m)\n',
                CMAKE + 'foreach(t x_test)\n  set_tests_properties(${t} PROPERTIES A 1)\n'
                        'endforeach()\n',
                CMAKE + 'foreach(t test)\n  set_tests_properties(x_${t} PROPERTIES A 1)\n'
                        'endforeach()\n',
                CMAKE + 'if(A)\n  target_link_libraries(x PRIVATE y)\nendif()\n',
                CMAKE + 'if(A)\n  add_test(NAME n COMMAND n)\n'
                        '  set_tests_properties(n PROPERTIES FIXTURES_SETUP f)\nendif()\n'):
            with self.subTest(new):
                self.assertEqual(self.why({self.F: new}), {'build'})

    def test_a_condition_that_is_split_moves_old_tests(self):
        body = CMAKE.splitlines(True)
        for more in ('else()\n', 'elseif(B)\n', 'endif()\nif(B)\n'):
            for at in range(len(body)):
                old = 'if(A)\n' + CMAKE + 'endif()\n'
                new = 'if(A)\n' + ''.join(body[:at] + [more] + body[at:]) + 'endif()\n'
                with self.subTest(new):
                    self.assertIn(None, reasons.command_changes(*map(reasons.commands,
                                                                     (old, new))))

    def test_a_source_more_is_not_the_build_s_reason(self):
        self.assertEqual(self.why({self.F: ('tests/x_test.cpp', 'tests/x_test.cpp tests/w.cpp')}),
                         set())
        self.assertEqual(self.why({self.F: ('tests/x_test.cpp', 'tests/w.cpp')}), {'build'})

    def test_the_reasons_in_words_name_their_files(self):
        self.write(self.F, CMAKE.replace('x_test.cpp LIBS x', 'x_test.cpp LIBS x y'))
        self.write('lib/y/src/y.cpp', 'int changed;\n')
        c = reasons.Change(self.root, {self.F, 'lib/y/src/y.cpp'}, FILES.get, Tables(self.root),
                           lambda: set(FILES))
        self.assertEqual(reasons.told(c.reasons(ENTRY), c.places[id(ENTRY)]),
                         'build (lib/x/CMakeLists.txt)')
        self.assertEqual(reasons.told({'build', 'elsewhere', 'function'}), 'function, build')
        self.assertEqual(reasons.told({'elsewhere', 'new cases'}), 'elsewhere, new cases')

    def test_a_file_that_does_not_parse_counts(self):
        self.assertEqual(self.why({self.F: CMAKE + 'add_library(\n'}), {'build'})

    def test_only_directories_above_the_test(self):
        self.assertEqual(self.why({'CMakeLists.txt': 'set(A 1)\n'}), {'build'})
        self.assertEqual(self.why({'lib/CMakeLists.txt': 'set(A 1)\n'}), {'build'})
        self.assertEqual(self.why({'lib/y/CMakeLists.txt': 'set(A 1)\n'}), set())
        self.assertEqual(self.why({'cmake/vtr.cmake': 'set(FLAGS -O3)\n'}), {'build'})
        self.assertEqual(self.why({'cmake/toolchains/arm.cmake': 'set(A 1)\n'}), set())

    def test_only_the_entry_s_preset(self):
        edit = {'CMakePresets.json': ('true, "cacheVariables": {"A": "1"}',
                                      'true, "cacheVariables": {"A": "2"}')}
        self.assertEqual(self.why(edit), {'build'})
        self.assertEqual(self.why(edit, {'preset': 'other'}), set())
        self.assertEqual(self.why({'CMakePresets.json': '{'}), {'build'})
        self.assertEqual(self.why(edit, {'preset': 'never was'}), {'build'})

    def test_a_test_that_is_gone_is_unknown(self):
        self.assertEqual(self.why({'lib/y/src/y.cpp': 'int y();\n'}, {'test': 'was_test'}),
                         {'unknown'})


class Elsewhere(Tree):
    def test_a_file_the_program_is_built_from(self):
        for path in ('lib/x/src/more.cpp', 'lib/x/include/x/x.hpp', 'lib/y/include/y/y.hpp',
                     'lib/y/src/y.cpp'):
            self.write('lib/x/tests/x_test.cpp', '#include <x/x.hpp>\n' + TEST)
            self.assertEqual(self.why({path: 'int changed;\n'}), {'elsewhere'}, path)
        self.assertEqual(self.why({'lib/z/src/z.cpp': 'int changed;\n'}), set())

    def test_the_component_of_the_program_s_target(self):
        self.write('lib/x/tests/x_test.cpp', '#include <y/y.hpp>\n' + TEST)
        # Of a wrapper's program only its target tells the sources.
        for test in ('script,x_test', 'wrapper'):
            self.assertEqual(self.why({'lib/y/src/y.cpp': 'int changed;\n'}, {'test': test}),
                             {'elsewhere'}, test)

    def test_a_script_s_directory_is_its_program(self):
        self.assertEqual(self.why({'lib/z/src/z.cpp': 'int changed;\n'}, {'test': 'script'}),
                         {'program', 'elsewhere'})
        self.write('lib/z/src/z.cpp', '#include <y/y.hpp>\n')
        self.assertEqual(self.why({'lib/y/src/y.cpp': 'int changed;\n'}, {'test': 'script'}),
                         {'elsewhere'})

    def test_a_command_s_is_the_mutated_file_s_directory(self):
        self.assertEqual(self.why({'lib/x/src/more.cpp': 'int changed;\n'}, {'cmd': 'true'}),
                         {'elsewhere'})
        self.assertEqual(self.why({'lib/y/src/y.cpp': 'int changed;\n'}, {'cmd': 'true'}), set())


class Main(unittest.TestCase):
    def test_a_reason_to_run_comes_before_one_to_leave_out(self):
        self.assertEqual(reasons.main_reason({'elsewhere', 'case'}), 'case')
        self.assertEqual(reasons.main_reason({'new cases', 'survivor'}), 'survivor')
        self.assertIsNone(reasons.main_reason(set()))


class Split(unittest.TestCase):
    def test_the_pieces_of_a_c_file(self):
        u = units.split('a.cpp', TEST)
        self.assertEqual([k[0] for k in u.functions],
                         ['helper', 'TEST_CASE("first: a")', 'TEST_CASE("second: b")'])
        self.assertEqual(u.scope, ['#include "model.hpp"', 'namespace {', 'rig: struct rig {',
                                   'rig: int n = 0;', '};', '}'])
        self.assertEqual(u.where[0], (6, 8, ('helper', 0)))

    def test_two_functions_of_one_name_are_two(self):
        u = units.split('a.cpp', 'int f() {\n  return 1;\n}\nint f(int) {\n  return 2;\n}\n')
        self.assertEqual(list(u.functions), [('f', 0), ('f', 1)])

    def test_a_function_s_head_over_several_lines_is_its_own(self):
        u = units.split('a.cpp', 'int k;\ntemplate <class T>\nint\nf(T a) {\n  return 1;\n}\n')
        self.assertEqual(u.scope, ['int k;'])
        self.assertEqual(u.where, [(2, 6, ('f', 0))])

    def test_a_raw_string_keeps_its_slashes(self):
        text = 'const char* a = R"(\n// x\n)";\n'
        self.assertEqual(units.strip_comments(text), text)
        self.assertNotIn('x', units.strip_comments('int a; // x\n'))

    def test_a_difference_no_piece_shows_is_a_helper_s(self):
        a = 'const char* a = "\\\n  x";\nTEST_CASE("a") {\n}\n'
        d = units.delta('a.cpp', a, a.replace('  x', ' x'))
        self.assertFalse(d.changed or d.gained or d.scope or d.added)

    def test_a_kind_of_file_with_no_functions(self):
        self.assertIsNone(units.split('a.txt', 'x\n'))
        self.assertIsNone(units.delta('a.py', 'x = 1\n', 'x = (\n'))


if __name__ == '__main__':
    unittest.main()
