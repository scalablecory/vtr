"""tools/gate_reach.py: what of a gate a branch's changes reach. Each reason for which a step
is NOT left out has a case of its own; ninja reads a hand-written build here, and builds
nothing."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import gate_reach  # noqa: E402

A = 'libraries/core/a'
REQUIRES = {A, 'libraries/core/b'}
TREE = {
    A + '/CMakeLists.txt': '# tools/spoken.py is only spoken of\n'
                           'add_test(NAME x COMMAND python3 tools/size/direct.py)\n',
    'cmake/vtr.cmake': 'execute_process(COMMAND python3 tools/shared.py)\n',
    'tools/size/direct.py': 'import os\nfrom lib import imported\n',
    'tools/lib/imported.py': '',
    'tools/shared.py': '',
    'tools/spoken.py': '',
    'tools/tests/direct.py': '',
}


class Tree(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.root = self.dir.name
        for path, text in TREE.items():
            self.write(path, text)

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)


class StandaloneRuns(Tree):
    """standalone_why: the step runs for each of these, and says for which."""

    def why(self, *changed):
        return gate_reach.standalone_why(A, REQUIRES, set(changed), self.root)

    def test_when_a_source_a_header_or_a_test_of_it_changed(self):
        for f in ('src/a.cpp', 'include/vtr/a/a.hpp', 'tests/a_test.cpp', 'CMakeLists.txt',
                  'fuzz/corpus/x'):
            self.assertEqual(self.why(A + '/' + f), '%s/%s changed' % (A, f))

    def test_when_a_cmake_file_of_a_component_it_requires_changed(self):
        for f in ('libraries/core/b/CMakeLists.txt', 'libraries/core/b/tests/x.cmake'):
            self.assertEqual(self.why(f), f + ' changed, which its configure reads')

    def test_when_a_cmake_file_every_test_is_made_with_changed(self):
        for f in ('tools/testing/CMakeLists.txt', 'tools/bench/CMakeLists.txt',
                  'hal/linux/allocators-hosted/CMakeLists.txt'):
            self.assertEqual(self.why(f), f + ' changed, which its configure reads')

    def test_when_anything_under_cmake_changed(self):
        for f in ('cmake/vtr.cmake', 'cmake/registry.json'):
            self.assertEqual(self.why(f), f + ' changed, which its configure reads')

    def test_when_a_tool_its_build_runs_changed(self):
        for f in ('tools/size/direct.py', 'tools/shared.py', 'tools/lib/imported.py'):
            self.assertEqual(self.why(f), f + ' changed, which its build may run')

    def test_when_a_tool_its_build_runs_is_gone(self):
        Path(self.root, 'tools/size/direct.py').unlink()
        self.assertIn('direct.py changed', self.why('tools/size/direct.py'))

    def test_when_git_cannot_tell(self):
        self.assertEqual(gate_reach.standalone_why(A, REQUIRES, None, self.root),
                         'git cannot tell what changed')


class StandaloneLeftOut(Tree):
    def test_when_only_these_changed(self):
        self.assertIsNone(gate_reach.standalone_why(A, REQUIRES, {
            A + '/README.md', A + '/CHANGELOG.md', A + '/tests/mutations.json',
            A + 'b/src/other.cpp', 'libraries/core/b/src/b.cpp',
            'libraries/core/c/CMakeLists.txt', 'tools/spoken.py', 'tools/tests/direct.py',
            'tools/testing/src/main.cpp', 'plan/tools.md'}, self.root))

    def test_the_changed_libraries_it_requires_are_told(self):
        changed = {'libraries/core/b/src/b.cpp', 'tools/testing/src/main.cpp',
                   'libraries/core/c/src/c.cpp', A + '/src/a.cpp'}
        self.assertEqual(gate_reach.changed_libraries(A, REQUIRES, changed), ['b', 'testing'])
        self.assertEqual(gate_reach.changed_libraries(
            A, REQUIRES, {'libraries/core/b/README.md'}), [])


class Interop(unittest.TestCase):
    def test_the_cases_run_on_gcc_when_the_quic_path_changed_or_git_cannot_tell(self):
        for f in ('libraries/net/quic/src/a.cpp', 'libraries/net/http3/src/a.cpp',
                  'tools/interop/interop_runner.py', 'examples/hello-web/qns/qns.cpp'):
            self.assertIsNone(gate_reach.interop_left_out('linux-gcc', {f}), f)
        self.assertIsNone(gate_reach.interop_left_out('linux-gcc', None))

    def test_they_are_left_out_elsewhere(self):
        self.assertEqual(gate_reach.interop_left_out('linux-asan', None),
                         'they run on linux-gcc alone')
        self.assertIn('no code of the QUIC path', gate_reach.interop_left_out(
            'linux-gcc', {'libraries/net/quic/README.md', 'libraries/net/tls/src/a.cpp'}))


NINJA = '''
rule CXX_EXECUTABLE_LINKER__x
  command = false
rule CXX_STATIC_LIBRARY_LINKER__x
  command = false
build libvtr_a.a: CXX_STATIC_LIBRARY_LINKER__x
build a_test: CXX_EXECUTABLE_LINKER__x | libvtr_a.a
build a_extra: CXX_EXECUTABLE_LINKER__x
build vtr/b/b_test: CXX_EXECUTABLE_LINKER__x
build vtr/b/b_example: CXX_EXECUTABLE_LINKER__x
build b_example: phony vtr/b/b_example
build vtr/b/b_helper: CXX_EXECUTABLE_LINKER__x
build vtr/b/b_read: CXX_EXECUTABLE_LINKER__x
build made: CXX_EXECUTABLE_LINKER__x | vtr/b/b_helper
build vtr/b/all: phony vtr/b/b_test vtr/b/b_example vtr/b/b_helper vtr/b/b_read
build vtr/c/c_test: CXX_EXECUTABLE_LINKER__x
build vtr/c/all: phony vtr/c/c_test
build all: phony a_test libvtr_a.a made vtr/b/all vtr/c/all
'''


class OwnWork(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.build = self.dir.name
        Path(self.build, 'build.ninja').write_text(NINJA)
        self.write_tests('add_test("a_test" "%s/a_test")\n'
                   'set_tests_properties("a_test" PROPERTIES LABELS "x;build-target:a_test")\n'
                   'add_test([=[a words]=] "%s/a_test" "words")\n'
                   'add_test(a_plain "/usr/bin/python3" "%s/vtr/b/b_read")\n'
                   'set_tests_properties(a_plain PROPERTIES LABELS "build-target:b_example")\n'
                   'subdirs("vtr/b")\n')
        Path(self.build, 'vtr/b').mkdir(parents=True)
        Path(self.build, 'vtr/b/CTestTestfile.cmake').write_text('add_test(b_test "x")\n')

    def write_tests(self, text):
        Path(self.build, 'CTestTestfile.cmake').write_text(
            text.replace('%s', str(Path(self.build).resolve())))

    def test_its_own_targets_and_those_its_tests_need_are_built(self):
        # What `all` holds in its directory, a target a label names, a file a command names.
        self.assertEqual(gate_reach.own_work(self.build).targets,
                         ['a_test', 'b_example', 'libvtr_a.a', 'made', 'vtr/b/b_read'])

    def test_a_directory_of_a_presets_tree_is_built_without_those_below_it(self):
        path = Path(self.build, 'build.ninja')
        path.write_text(NINJA.replace('vtr/b/b_read\nbuild vtr/c/c_test',
                                      'vtr/b/b_read vtr/c/all\nbuild vtr/c/c_test'))
        self.assertEqual(gate_reach.of_directory(self.build, 'b'), [
            'vtr/b/b_example', 'vtr/b/b_helper', 'vtr/b/b_read', 'vtr/b/b_test'])
        self.assertEqual(gate_reach.of_directory(self.build, 'none'), [])

    def test_only_the_tests_of_its_own_cmake_files_run(self):
        self.assertEqual(gate_reach.own_work(self.build).tests,
                         ['a words', 'a_plain', 'a_test'])

    def test_the_programs_left_out_are_counted_per_component(self):
        own = gate_reach.own_work(self.build)
        self.assertEqual(own.left_out, {'b': 1, 'c': 1})
        self.assertEqual(own.note(),
                         '2 programs of 2 required components not built or run (b 1, c 1)')

    def test_nothing_is_told_without_the_files_that_tell(self):
        Path(self.build, 'CTestTestfile.cmake').unlink()
        self.assertIsNone(gate_reach.own_work(self.build))
        self.write_tests('')
        Path(self.build, 'build.ninja').write_text('not ninja\n')
        self.assertIsNone(gate_reach.own_work(self.build))


class Reach(unittest.TestCase):
    """gate --changed: which steps a set of changes reaches."""

    def reach(self, *changed):
        def owner(path):
            parts = path.split('/')
            return (parts[2], '/'.join(parts[:3])) if parts[0] == 'libraries' else None
        return gate_reach.Reach(set(changed), owner)

    def test_a_component_is_reached_by_any_file_of_it(self):
        reach = self.reach('libraries/net/a/README.md', 'libraries/net/b/src/b.cpp', 'x.md')
        self.assertEqual(reach.components, {
            'a': ('libraries/net/a', ['libraries/net/a/README.md']),
            'b': ('libraries/net/b', ['libraries/net/b/src/b.cpp'])})

    def test_the_tests_run_for_code_a_test_or_a_cmake_file(self):
        for f in ('src/a.cpp', 'tests/a_test.cpp', 'CMakeLists.txt', 'fuzz/corpus/x',
                  'benchmarks/a_bench.cpp'):
            self.assertIsNone(self.reach('libraries/net/a/' + f).tests_left_out('a'), f)

    def test_the_tests_are_left_out_for_documents_and_specs(self):
        self.assertEqual(self.reach(*('libraries/net/a/' + f for f in (
            'README.md', 'CHANGELOG.md', 'tests/mutations.json'))).tests_left_out('a'),
            'only its documents or mutation specs changed')

    def test_what_every_component_is_built_with_reaches_every_step(self):
        for f in ('cmake/vtr.cmake', 'cmake/registry.json', 'CMakePresets.json',
                  'CMakeLists.txt', 'tools/testing/src/main.cpp', 'tools/bench/include/b.hpp',
                  'tests/freestanding/probe.cpp'):
            reach = self.reach('libraries/net/a/README.md', f)
            self.assertEqual(reach.everywhere, [f])
            self.assertIsNone(reach.tests_left_out('a'))
            self.assertIsNone(reach.probe_left_out(['a']))
        self.assertEqual(self.reach('cmake/README.md', 'tools/check.py').everywhere, [])

    def test_the_link_probe_runs_for_what_an_image_may_link(self):
        for f in ('src/a.cpp', 'include/vtr/a/a.hpp', 'CMakeLists.txt', 'link.ld'):
            self.assertIsNone(self.reach(
                'libraries/net/b/README.md', 'libraries/net/a/tests/a_test.cpp',
                'libraries/net/a/' + f).probe_left_out(['a', 'b']), f)

    def test_the_link_probe_is_left_out_for_tests_and_documents(self):
        reach = self.reach(*('libraries/net/a/' + f for f in (
            'tests/a_test.cpp', 'benchmarks/a.cpp', 'examples/a.cpp', 'fuzz/a.cpp',
            'README.md')))
        self.assertIn('only documents and tests/, benchmarks/, examples/, fuzz/ changed',
                      reach.probe_left_out(['a']))


class Lists(unittest.TestCase):
    def test_a_long_list_is_cut_and_counted(self):
        self.assertEqual(gate_reach.list_some({'b', 'a'}), 'a, b')
        self.assertEqual(gate_reach.list_some('abcd', 2), 'a, b and 2 more')

    def test_the_slowest_come_first(self):
        out = (' 1/3 Test  #1: a ....   Passed    0.10 sec\n'
               ' 2/3 Test  #2: b ....***Failed    3.00 sec\n'
               ' 3/3 Test  #3: c ....***Timeout  20.05 sec\n')
        self.assertEqual(gate_reach.slowest(out, 2), [(20.05, 'c'), (3.0, 'b')])


if __name__ == '__main__':
    unittest.main()
