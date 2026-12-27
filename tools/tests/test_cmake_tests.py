"""tools/cmake_tests.py: empty list elements, read as CMake reads them (each expected value
was printed by `cmake -P`, CMake 4.5, on the same script); each test's sources and the
TEST_CASE names in a file."""
import importlib.util
import json
import os
from pathlib import Path
import re
import tempfile
import unittest

_TOOL = Path(__file__).resolve().parents[1] / 'cmake_tests.py'
_spec = importlib.util.spec_from_file_location('vtr_cmake_tests_tool', _TOOL)
ct = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ct)


def run(src):
    it = ct.Interp({})
    it.run(ct._blocks(ct.parse(src))[0])
    return it


class ThisTree(unittest.TestCase):
    def test_the_trees_cmake_files_are_followed(self):
        """A command the reader lacks leaves every spec's test names on that preset unchecked
        with a note only (mutate.py --check-spec): the file must use another, or the reader
        learn it. Reads the checkout, writes nothing."""
        for preset in ('linux-gcc', 'kvm-x86_64'):
            with self.subTest(preset=preset):
                try:
                    names = ct.test_names(preset)
                except ct.Unsupported as e:
                    self.fail(str(e))
                self.assertIn({'linux-gcc': 'quic_runner_quic_go_retry',
                               'kvm-x86_64': 'hello_web_qemu'}[preset], names)

    def test_an_application_is_built_where_a_gate_looks_for_it(self):
        """That is vtr/<name> in the build, whichever CMake file adds it: elsewhere the gate
        fails on a target that does not exist. Reads the checkout, writes nothing."""
        files = [ct.ROOT + '/CMakeLists.txt', *Path(ct.ROOT, 'tests').glob('*/CMakeLists.txt')]
        added = [found for file in files for found in re.findall(
            r'^\s*add_subdirectory\((?:\$\{VTR_ROOT\}/)?examples/([\w-]+)\s*([^)]*)\)',
            Path(file).read_text(encoding='utf-8'), re.M)]
        self.assertIn('contour-windows', [name for name, _ in added])
        self.assertIn('web-app', [name for name, _ in added])
        self.assertEqual([(name, where) for name, where in added
                          if where.strip('"') != '${CMAKE_BINARY_DIR}/vtr/' + name], [])


class GlobalProperties(unittest.TestCase):
    def test_a_global_property_reads_back_what_was_set(self):
        it = run('get_property(a GLOBAL PROPERTY P)\nset_property(GLOBAL PROPERTY P TRUE)\n'
                 'get_property(b GLOBAL PROPERTY P)\n')
        self.assertEqual((it.scope['a'], it.scope['b']), ('', 'TRUE'))

    def test_append_adds_to_a_global_property(self):
        it = run('set_property(GLOBAL APPEND PROPERTY Q a)\n'
                 'set_property(GLOBAL APPEND PROPERTY Q b)\n'
                 'get_property(q GLOBAL PROPERTY Q)\n')
        self.assertEqual(it.scope['q'], 'a;b')

    def test_a_definition_guard_reads_a_component_once(self):
        # vtr_library's VTR_DEFINING_<target>: a cycle through tests must not define twice.
        it = run('function(lib)\n  get_property(d GLOBAL PROPERTY DEF)\n  if(d)\n    return()\n'
                 '  endif()\n  set_property(GLOBAL PROPERTY DEF TRUE)\n'
                 '  add_test(NAME once COMMAND z)\nendfunction()\nlib()\nlib()\n')
        self.assertEqual(it.tests, ['once'])


class LinksAndWords(unittest.TestCase):
    def test_links_gather_every_call_without_the_scope_words(self):
        it = run('add_library(a STATIC a.cpp)\ntarget_link_libraries(a PUBLIC b PRIVATE c)\n'
                 'target_link_libraries(a INTERFACE d)\ntarget_link_libraries(e f)\n')
        self.assertEqual(it.links, {'a': ['b', 'c', 'd'], 'e': ['f']})

    def test_the_sources_of_a_library_are_kept_apart_from_an_executables(self):
        it = run('add_library(a STATIC a.cpp)\ntarget_sources(a PRIVATE b.cpp)\n'
                 'add_library(v::a ALIAS a)\nadd_library(h INTERFACE)\nadd_executable(x x.cpp)\n')
        names = {n: [os.path.basename(f) for f in s] for n, s in it.library_sources.items()}
        self.assertEqual(names, {'a': ['a.cpp', 'b.cpp'], 'h': []})
        self.assertEqual(list(it.sources), ['x'])

    def test_words_are_the_tests_whole_command(self):
        it = run('set(m --machine virt)\nadd_test(NAME t COMMAND python3 r.py ${m} "a b")\n')
        self.assertEqual(it.words, {'t': ['python3', 'r.py', '--machine', 'virt', 'a b']})

    def test_a_disabled_test_is_known(self):
        it = run('add_test(NAME a COMMAND x)\nadd_test(NAME b COMMAND x)\n'
                 'add_test(NAME c COMMAND x)\n'
                 'set_tests_properties(a b PROPERTIES TIMEOUT 9 DISABLED TRUE)\n'
                 'set_tests_properties(c PROPERTIES DISABLED OFF LABELS "x;y")\n')
        self.assertEqual(it.disabled, {'a', 'b'})

    def test_a_tests_labels_are_set_and_added_to(self):
        it = run('add_test(NAME a COMMAND x)\nadd_test(NAME b COMMAND x)\n'
                 'set_tests_properties(a b PROPERTIES TIMEOUT 9 LABELS "qemu;long")\n'
                 'set_property(TEST a APPEND PROPERTY LABELS "quiet;x" y)\n'
                 'set_property(TEST b PROPERTY LABELS z)\n'
                 'set_property(TEST b PROPERTY TIMEOUT 3)\n')
        self.assertEqual(it.labels, {'a': ['qemu', 'long', 'quiet', 'x', 'y'], 'b': ['z']})


class Includes(unittest.TestCase):
    """A file that two directories include, as the web app's cmake/common.cmake is."""

    def read(self, common):
        with tempfile.TemporaryDirectory() as root:
            for d in ('a', 'b'):
                Path(root, d).mkdir()
                Path(root, d, 'CMakeLists.txt').write_text(
                    'include("${CMAKE_SOURCE_DIR}/common.cmake")\n'
                    'add_test(NAME %s COMMAND x ${deps})\n' % d)
            Path(root, 'common.cmake').write_text(common)
            Path(root, 'CMakeLists.txt').write_text('add_subdirectory(a)\nadd_subdirectory(b)\n')
            Path(root, 'CMakePresets.json').write_text(
                json.dumps({'configurePresets': [{'name': 'p'}]}))
            return ct.interpret('p', root).words

    def test_each_directory_gets_the_variables_of_a_file_without_a_guard(self):
        self.assertEqual(self.read('set(deps web)\n'), {'a': ['x', 'web'], 'b': ['x', 'web']})

    def test_a_guarded_file_runs_once(self):
        self.assertEqual(self.read('include_guard(GLOBAL)\nset(deps web)\n'),
                         {'a': ['x', 'web'], 'b': ['x']})


class EmptyListItems(unittest.TestCase):
    def test_list_length_counts_empty_items(self):
        it = run('set(L "" a "" b)\nlist(LENGTH L n)\n')
        self.assertEqual(it.scope['n'], '4')

    def test_list_get_indexes_past_empty_items(self):
        it = run('set(L "" a "" b)\nlist(GET L 3 g)\nlist(GET L 2 e)\n')
        self.assertEqual(it.scope['g'], 'b')
        self.assertEqual(it.scope['e'], '')

    def test_an_empty_first_item_keeps_the_others_in_place(self):
        # The web_refused_expect shape: item 0 empty, item 1 the first expectation.
        it = run('set(L "" "first" "second")\nlist(LENGTH L n)\nlist(GET L 1 g)\n')
        self.assertEqual((it.scope['n'], it.scope['g']), ('3', 'first'))

    def test_foreach_in_lists_visits_empty_items(self):
        it = run('set(L "" a "" b)\nset(c 0)\nforeach(x IN LISTS L)\n'
                 '  math(EXPR c "${c} + 1")\nendforeach()\n')
        self.assertEqual(it.scope['c'], '4')

    def test_in_list_finds_an_empty_item(self):
        it = run('set(L "" a)\nif("" IN_LIST L)\n  set(r yes)\nendif()\n')
        self.assertEqual(it.scope.get('r'), 'yes')

    def test_append_and_find_keep_positions(self):
        it = run('set(L "" a "" b)\nlist(APPEND L "")\nlist(LENGTH L n)\n'
                 'list(FIND L b f)\nset(E "")\nlist(APPEND E "")\nlist(LENGTH E m)\n')
        self.assertEqual((it.scope['n'], it.scope['f'], it.scope['m']), ('5', '3', '0'))

    def test_remove_item_keeps_empty_items(self):
        it = run('set(L "" a "" b "")\nlist(REMOVE_ITEM L a)\n')
        self.assertEqual(it.scope['L'], ';;b;')

    def test_an_unquoted_expansion_still_drops_empty_items(self):
        it = run('set(L "" a "" b)\nset(M ${L})\nlist(LENGTH M n)\n')
        self.assertEqual(it.scope['n'], '2')

    def test_the_empty_string_is_the_empty_list(self):
        self.assertEqual(ct.split_list('', keep_empty=True), [])
        self.assertEqual(ct.split_list(';a', keep_empty=True), ['', 'a'])
        self.assertEqual(ct.split_list(';a'), ['a'])
        self.assertEqual(ct.split_list('a\\;b;', keep_empty=True), ['a;b', ''])


class TestSources(unittest.TestCase):
    """test_sources(): each test's executable's sources, for mutate.py's filter check."""

    def test_sources_of_an_executable_and_none_for_a_script(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CMakePresets.json').write_text(json.dumps(
                {'configurePresets': [{'name': 'p'}]}))
            Path(d, 'sub').mkdir()
            Path(d, 'CMakeLists.txt').write_text('add_subdirectory(sub)\n')
            Path(d, 'sub', 'CMakeLists.txt').write_text(
                'add_executable(t a.cpp)\ntarget_sources(t PRIVATE b.cpp)\n'
                'add_test(NAME t COMMAND t --x)\nadd_test(NAME g COMMAND $<TARGET_FILE:t>)\n'
                'add_test(NAME s COMMAND python3 s.py)\n')
            got = ct.test_sources('p', d)
            want = [os.path.join(d, 'sub', 'a.cpp'), os.path.join(d, 'sub', 'b.cpp')]
            self.assertEqual(got, {'t': want, 'g': want, 's': None})

    def test_dirs_name_the_directory_that_added_each_test(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CMakePresets.json').write_text(json.dumps(
                {'configurePresets': [{'name': 'p'}]}))
            Path(d, 'lib', 'a', 'tests').mkdir(parents=True)
            Path(d, 'CMakeLists.txt').write_text('add_subdirectory(lib/a)\n'
                                                 'add_test(NAME top COMMAND x)\n')
            Path(d, 'lib', 'a', 'CMakeLists.txt').write_text(
                'add_test(NAME a_test COMMAND x)\nadd_subdirectory(tests)\n')
            Path(d, 'lib', 'a', 'tests', 'CMakeLists.txt').write_text(
                'add_test(NAME a_deep COMMAND x)\n')
            self.assertEqual(ct.test_dirs('p', d), {'top': '.', 'a_test': 'lib/a',
                                                    'a_deep': 'lib/a/tests'})

    def test_a_relative_root_is_refused(self):
        for root in ('.', '', 'a/b'):
            with self.assertRaisesRegex(ValueError, 'given absolute, not as %r' % root):
                ct.test_dirs('linux-gcc', root)

    def test_case_names_join_wrapped_literals(self):
        text = 'int x;\nTEST_CASE("one" " two") {\n}\n  TEST_CASE("three") {}\n'
        self.assertEqual(list(ct.case_names(text)), [(2, 'one two'), (4, 'three')])


class Commands(unittest.TestCase):
    def test_list_join_puts_the_glue_between_items(self):
        self.assertEqual(run('set(L a b c)\nlist(JOIN L "-" out)\n').scope['out'], 'a-b-c')

    def test_string_regex_match_sets_the_match_and_its_groups(self):
        it = run('string(REGEX MATCH "^14\\\\.([0-9]+)" m "14.37.1")\n')
        self.assertEqual((it.scope['m'], it.scope['CMAKE_MATCH_1']), ('14.37', '37'))
        self.assertEqual(run('string(REGEX MATCH "x" m "abc")\n').scope['m'], '')

    def test_list_filter_keeps_or_drops_the_matches(self):
        both = 'set(L ab b cab)\nlist(FILTER L %s REGEX "^a")\n'
        self.assertEqual(run(both % 'INCLUDE').scope['L'], 'ab')
        self.assertEqual(run(both % 'EXCLUDE').scope['L'], 'b;cab')

    def test_a_json_error_variable_tells_a_present_member_from_an_absent_one(self):
        get = 'string(JSON v ERROR_VARIABLE e GET [[{"a":{"b":"c"}}]] a %s)\n'
        found, absent = run(get % 'b').scope, run(get % 'x').scope
        self.assertEqual((found['v'], found['e']), ('c', 'NOTFOUND'))
        self.assertEqual((absent['v'], absent['e']), ('a-x-NOTFOUND', "member 'a x' not found"))
        with self.assertRaises(KeyError):
            run('string(JSON v GET [[{"a":1}]] x)\n')

    def test_a_directorys_tests_are_its_own(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CMakePresets.json').write_text(json.dumps(
                {'configurePresets': [{'name': 'p'}]}))
            Path(d, 'sub').mkdir()
            Path(d, 'CMakeLists.txt').write_text(
                'add_test(NAME top COMMAND x)\nadd_subdirectory(sub)\n'
                'get_property(own DIRECTORY sub PROPERTY TESTS)\n'
                'foreach(t IN LISTS own)\n  add_test(NAME of_${t} COMMAND x)\nendforeach()\n')
            Path(d, 'sub', 'CMakeLists.txt').write_text('add_test(NAME low COMMAND x)\n')
            self.assertEqual(ct.test_names('p', d), ['top', 'of_low', 'low'])


class Inherits(unittest.TestCase):
    """A preset's variables from every parent its `inherits` list names."""

    def test_each_parent_counts_and_the_first_wins(self):
        text = json.dumps({'configurePresets': [
            {'name': 'base', 'cacheVariables': {'A': '1', 'B': 'base'}},
            {'name': 'more', 'cacheVariables': {'B': 'more', 'C': {'type': 'BOOL',
                                                                  'value': 'ON'}}},
            {'name': 'p', 'inherits': ['base', 'more'], 'cacheVariables': {'D': 'own'}},
            {'name': 'q', 'inherits': 'p', 'cacheVariables': {'A': 'q'}}]})
        self.assertEqual(ct.preset_of(text, 'p', '')[0],
                         {'A': '1', 'B': 'base', 'C': 'ON', 'D': 'own'})
        self.assertEqual(ct.preset_of(text, 'q', '')[0],
                         {'A': 'q', 'B': 'base', 'C': 'ON', 'D': 'own'})

    def test_an_option_a_second_parent_sets_selects_tests(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CMakePresets.json').write_text(json.dumps({'configurePresets': [
                {'name': 'base'}, {'name': 'on', 'cacheVariables': {'X': 'ON'}},
                {'name': 'p', 'inherits': ['base', 'on']}, {'name': 'plain',
                                                            'inherits': 'base'}]}))
            Path(d, 'CMakeLists.txt').write_text(
                'option(X "x" OFF)\nif(X)\n  add_test(NAME with COMMAND x)\nendif()\n'
                'add_test(NAME always COMMAND x)\n')
            self.assertEqual(ct.test_names('p', d), ['with', 'always'])
            self.assertEqual(ct.test_names('plain', d), ['always'])


class WindowsPreset(unittest.TestCase):
    """A preset whose toolchain file targets Windows."""

    def names(self, toolchain):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CMakePresets.json').write_text(json.dumps({'configurePresets': [
                {'name': 'p', 'toolchainFile': '${sourceDir}/t.cmake'}]}))
            Path(d, 't.cmake').write_text(toolchain)
            Path(d, 'CMakeLists.txt').write_text(
                'if(WIN32)\n  add_test(NAME win COMMAND x)\nelse()\n'
                '  add_test(NAME other COMMAND x)\nendif()\n')
            return ct.test_names('p', d)

    def test_win32_follows_the_toolchain_files_system(self):
        self.assertEqual(self.names('set(CMAKE_SYSTEM_NAME Windows)\n'), ['win'])
        self.assertEqual(self.names('set(CMAKE_SYSTEM_NAME Generic)\n'), ['other'])

    def test_a_toolchain_that_names_the_hosts_system_cross_compiles(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CMakePresets.json').write_text(json.dumps({'configurePresets': [
                {'name': 'p', 'toolchainFile': '${sourceDir}/t.cmake'},
                {'name': 'native'}]}))
            Path(d, 't.cmake').write_text('set(CMAKE_SYSTEM_NAME Linux)\n')
            Path(d, 'CMakeLists.txt').write_text(
                'if(CMAKE_CROSSCOMPILING)\n  add_test(NAME cross COMMAND x)\nelse()\n'
                '  add_test(NAME native COMMAND x)\nendif()\n'
                'if(CMAKE_SYSTEM_NAME STREQUAL "Linux")\n  add_test(NAME linux COMMAND x)\n'
                'endif()\n')
            self.assertEqual(ct.test_names('p', d), ['cross', 'linux'])
            self.assertEqual(ct.test_names('native', d), ['native', 'linux'])
            Path(d, 't.cmake').write_text('set(SOMETHING_ELSE 1)\n')
            self.assertEqual(ct.test_names('p', d), ['native', 'linux'])

    def test_the_tools_paths_need_not_exist_on_this_machine(self):
        self.assertEqual(self.names(
            'if(NOT VTR_WINDOWS_VC_ROOT OR NOT VTR_WINDOWS_SDK_ROOT OR\n'
            '   NOT VTR_WINDOWS_SDK_VERSION)\n  message(FATAL_ERROR "none")\nendif()\n'
            'set(CMAKE_SYSTEM_NAME Windows)\n'), ['win'])


class CrossCompiling(unittest.TestCase):
    def test_it_is_set_when_the_toolchain_file_names_the_system(self):
        # CMake's rule: also for this machine's own system, as linux-aarch64's file does.
        for toolchain, want in (('set(CMAKE_SYSTEM_NAME Linux)\n', ['cross', 'linux']),
                                ('set(CMAKE_SYSTEM_NAME Generic)\n', ['cross']),
                                ('set(CMAKE_CXX_COMPILER g++)\n', ['linux'])):
            with self.subTest(toolchain), tempfile.TemporaryDirectory() as d:
                Path(d, 'CMakePresets.json').write_text(json.dumps({'configurePresets': [
                    {'name': 'p', 'toolchainFile': '${sourceDir}/t.cmake'}]}))
                Path(d, 't.cmake').write_text(toolchain)
                Path(d, 'CMakeLists.txt').write_text(
                    'if(CMAKE_CROSSCOMPILING)\n  add_test(NAME cross COMMAND x)\nendif()\n'
                    'if(CMAKE_SYSTEM_NAME STREQUAL "Linux")\n  add_test(NAME linux COMMAND x)\n'
                    'endif()\n')
                self.assertEqual(ct.test_names('p', d), want)


class Difference(unittest.TestCase):
    """difference(): what --self-test prints when the reading and ctest disagree."""

    def test_equal_lists_differ_in_nothing(self):
        self.assertEqual(ct.difference(['a', 'b'], ['a', 'b']), '')

    def test_missing_and_extra_names_are_named(self):
        self.assertEqual(ct.difference(['a', 'x'], ['a', 'b', 'c']),
                         'missing b, c; extra x')

    def test_a_name_registered_twice_is_named_with_both_counts(self):
        # The counts differ while the sets agree: once reported as "another order".
        self.assertEqual(ct.difference(['a', 'b', 'b'], ['b', 'a']),
                         'duplicated b (2 read, 1 in ctest)')
        self.assertEqual(ct.difference(['a'], ['a', 'a']), 'duplicated a (1 read, 2 in ctest)')

    def test_only_the_order_differs(self):
        self.assertEqual(ct.difference(['b', 'a'], ['a', 'b']), 'same names, another order')

    def test_a_long_list_is_cut_with_a_count(self):
        self.assertEqual(ct.difference([], ['a', 'b', 'c'], shown=2), 'missing a, b (1 more)')
        self.assertEqual(ct.difference(['a', 'a', 'b', 'b', 'c', 'c'], ['a', 'b', 'c'], shown=1),
                         'duplicated a (2 read, 1 in ctest) (2 more)')


if __name__ == '__main__':
    unittest.main()
