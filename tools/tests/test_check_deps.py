"""tools/check-deps/check_deps.py: includes into another component's tests/, examples/,
fuzz/ or detail/, as a ratchet (phase 13h B8). Mutations: tools/tests/check_deps_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'check-deps'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_deps
from test_docs_check import tree
import unbuilt

UNITS = {
    'libraries/net/netstack/CMakeLists.txt': '',
    'libraries/net/netstack/tests/sim_network.hpp': '',
    'libraries/net/netstack/include/vtr/net/detail/stack_internal.hpp': '',
    'libraries/net/netstack/src/stack.cpp': '#include <vtr/net/detail/stack_internal.hpp>\n',
    'libraries/net/dns/CMakeLists.txt': '',
    'libraries/security/x509/CMakeLists.txt': '',
    'libraries/security/x509/tests/certs.hpp': '',
    'hal/arm/CMakeLists.txt': '',
    'hal/arm/tests/pl011_model.hpp': '',
    'hal/arm/fuzz/pl011_fuzz.cpp': '#include "../tests/pl011_model.hpp"\n',  # its own
    'hal/rp2350/CMakeLists.txt': '',
    'examples/web-app/CMakeLists.txt': '',
    'tests/audio-model/reference.hpp': '',
}


def found(extra):
    files = dict(UNITS)
    files.update(extra)
    with tree(files) as root:
        return check_deps.foreign_includes(root, sorted(f for f in files if not f.endswith('/')))


class ForeignIncludes(unittest.TestCase):
    def test_own_private_headers_and_shared_tests_are_allowed(self):
        self.assertEqual(found({'examples/web-app/sim.cpp':
                                '#include "../../tests/audio-model/reference.hpp"\n'}), set())

    def test_cmake_include_directory_forms(self):
        cmake = ('target_include_directories(dns_test PRIVATE\n'
                 '  ${VTR_ROOT}/libraries/net/netstack/tests)\n'
                 'set(x509_dir ${VTR_ROOT}/libraries/security/x509)\n'
                 'target_include_directories(t PRIVATE ${x509_dir}/tests include)\n'
                 'target_include_directories(u PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)\n')
        self.assertEqual(found({'libraries/net/dns/CMakeLists.txt': cmake}), {
            'libraries/net/dns/CMakeLists.txt -> libraries/net/netstack/tests',
            'libraries/net/dns/CMakeLists.txt -> libraries/security/x509/tests'})

    def test_root_relative_cmake_path(self):
        self.assertEqual(found({'CMakeLists.txt': 'target_include_directories(x PRIVATE '
                                'libraries/net/netstack/tests)\n'}),
                         {'CMakeLists.txt -> libraries/net/netstack/tests'})

    def test_quoted_include_reaching_another_component(self):
        self.assertEqual(found({'hal/rp2350/tests/uart_test.cpp':
                                '#include "../../arm/tests/pl011_model.hpp"\n'}),
                         {'hal/rp2350/tests/uart_test.cpp -> hal/arm/tests/pl011_model.hpp'})

    def test_detail_header_of_another_component(self):
        self.assertEqual(found({'libraries/net/dns/src/dns.cpp':
                                '#include <vtr/net/detail/stack_internal.hpp>\n'}),
                         {'libraries/net/dns/src/dns.cpp -> <vtr/net/detail/stack_internal.hpp>'})

    def test_research_probes_may_include_internals(self):
        self.assertEqual(found({'research/probe/p.cpp':
                                '#include <vtr/net/detail/stack_internal.hpp>\n'}), set())


class Ratchet(unittest.TestCase):
    def run_ratchet(self, allowed, extra):
        files = dict(UNITS)
        files.update(extra)
        files[check_deps.FOREIGN_RATCHET] = json.dumps({'allowed': allowed})
        with tree(files) as root:
            orig = check_deps.foreign_includes
            listed = sorted(f for f in files if f.endswith(('.cpp', '.hpp', '.txt')))
            check_deps.foreign_includes = lambda r: orig(r, listed)
            try:
                return check_deps.check_foreign_includes(root)
            finally:
                check_deps.foreign_includes = orig

    CASE = {'hal/rp2350/tests/uart_test.cpp': '#include "../../arm/tests/pl011_model.hpp"\n'}
    ENTRY = 'hal/rp2350/tests/uart_test.cpp -> hal/arm/tests/pl011_model.hpp'

    def test_listed_case_passes(self):
        self.assertEqual(self.run_ratchet([self.ENTRY], self.CASE), [])

    def test_new_case_fails_with_its_remedy(self):
        errors = self.run_ratchet([], self.CASE)
        self.assertEqual(len(errors), 1)
        self.assertTrue(errors[0].startswith(self.ENTRY + ':'))
        self.assertIn('testing/', errors[0])

    def test_stale_entry_fails(self):
        errors = self.run_ratchet([self.ENTRY], {})
        self.assertEqual(len(errors), 1)
        self.assertIn('no longer found; remove the entry', errors[0])


class Libraries(unittest.TestCase):
    def test_the_windows_components_are_checked_too(self):
        # {name: kind}: the build directory's entry wins over the CMake files' reading.
        def entries(kinds):
            return [{'name': n, 'dir': '/r/' + n, 'kind': k, 'deps': []}
                    for n, k in kinds.items()]
        read = mock.Mock(side_effect=lambda preset: preset)
        with tree({'b/vtr-manifest.json': json.dumps(entries({'core': 'portable'}))}) as root, \
                mock.patch.object(check_deps.cmake_tests, 'interpret', read), \
                mock.patch.object(check_deps.cmake_tests, 'manifest_of',
                                  return_value=entries({'core': 'x', 'iocp': 'hosted'})):
            libs = check_deps.libraries(os.path.join(root, 'b'))
        self.assertEqual({n: e['kind'] for n, e in libs.items()},
                         {'core': 'portable', 'iocp': 'hosted'})
        read.assert_called_once_with('windows-clang')


class Commit(unittest.TestCase):
    """`--commit FILE...`: no build tree, and the sources that nothing builds."""
    FILES = {'libraries/core/a/src/a.cpp': '', 'libraries/core/a/tests/a_test.cpp': '',
             'libraries/core/a/tests/a_refused.cpp': '', 'hal/windows/w/tests/w_test.cpp': '',
             'libraries/core/a/tests/new_test.cpp': '', 'research/x.cpp': '',
             'hal/riscv/src/plic.cpp': '', 'hal/riscv/CMakeLists.txt': 'if(X)\n src/plic.cpp\n',
             'libraries/core/a/tests/a_test.py': 'compile("a_refused.cpp")\n',
             'tools/tests/test_x.py': 'new_test.cpp\n'}

    @staticmethod
    def preset(root, sources, library=()):
        return mock.Mock(sources={'x': [os.path.join(root, f) for f in sources]},
                         library_sources={'y': [os.path.join(root, f) for f in library]})

    def unbuilt(self, files):
        with tree(self.FILES) as root:
            subprocess.run(['git', 'init', '-q'], cwd=root, check=True)
            linux = self.preset(root, ['libraries/core/a/tests/a_test.cpp'],
                                ['libraries/core/a/src/a.cpp'])
            windows = self.preset(root, ['hal/windows/w/tests/w_test.cpp'])
            return unbuilt.unbuilt(root, files, (linux, windows))

    def test_a_source_that_no_target_has_and_nothing_names_is_unbuilt(self):
        self.assertEqual(self.unbuilt(list(self.FILES)), ['libraries/core/a/tests/new_test.cpp'])

    def test_a_removed_file_and_a_header_are_not(self):
        self.assertEqual(self.unbuilt(['libraries/core/a/tests/gone.cpp',
                                       'libraries/core/a/a.hpp']), [])

    def test_one_fails_the_check_that_else_reads_the_cmake_files(self):
        for missing, errors, want in (([], 0, 0), (['a.cpp'], 0, 1), ([], 1, 1)):
            said = io.StringIO()
            with mock.patch.object(check_deps.cmake_tests, 'interpret', side_effect=str), \
                    mock.patch.object(check_deps.cmake_tests, 'manifest_of',
                                      side_effect=lambda p: [{'name': p}]), \
                    mock.patch.object(check_deps.unbuilt, 'unbuilt', return_value=missing), \
                    mock.patch.object(check_deps, 'check', return_value=errors) as check, \
                    contextlib.redirect_stdout(said):
                self.assertEqual(check_deps.commit(['a.cpp']), want)
            self.assertEqual(sorted(check.call_args[0][0]), ['linux-gcc', 'windows-clang'])
            self.assertEqual('a.cpp: nothing builds it' in said.getvalue(), bool(missing))


class Includes(unittest.TestCase):
    """certs is portable; the Linux and the Windows part have the same header each."""
    HEADER = '#include <vtr/certs/system.hpp>\n'

    def errors(self, extra, deps=()):
        files = {'l/include/vtr/certs/system.hpp': '', 'w/include/vtr/certs/system.hpp': '',
                 'c/include/vtr/certs/certs.hpp': '', 'app/src/a.cpp': '', **extra}
        with tree(files) as root:
            libs = {n: {'dir': os.path.join(root, n)} for n in ('c', 'l', 'w', 'app')}
            closures = {'c': set(), 'l': {'c'}, 'w': {'c'}, 'app': set(deps)}
            return check_deps.include_errors(libs, closures, root)

    def test_each_part_may_include_its_own_header_of_the_shared_name(self):
        self.assertEqual(self.errors({'l/src/a.cpp': self.HEADER, 'w/src/a.cpp': self.HEADER}),
                         [])

    def test_either_part_as_a_dependency_is_enough(self):
        for part in 'lw':
            with self.subTest(part):
                self.assertEqual(self.errors({'app/src/a.cpp': self.HEADER}, part), [])

    def test_a_library_that_depends_on_neither_is_named(self):
        got = self.errors({'app/src/a.cpp': '\n' + self.HEADER}, 'c')
        self.assertEqual(len(got), 1)
        self.assertTrue(got[0].startswith('app/src/a.cpp:2: app includes <vtr/certs/system.hpp>'),
                        got)


class SystemPages(unittest.TestCase):
    ENTRY = {'library': 'memory', 'linux': 'memory-linux', 'windows': 'memory-windows'}
    MAKERS = ['hal/linux/memory-linux', 'hal/windows/memory-windows']
    LIBS = {'memory': {'kind': 'portable', 'deps': []},
            'memory-linux': {'kind': 'hosted', 'deps': ['memory']}}

    def errors(self, makers=None, **libs):
        return check_deps.system_page_errors(self.ENTRY, makers or self.MAKERS,
                                             {**self.LIBS, **libs})

    def test_the_named_backends_pass(self):
        self.assertEqual(self.errors(), [])

    def test_a_page_source_that_the_registry_does_not_name(self):
        got = self.errors(self.MAKERS + ['hal/linux/other'])
        self.assertEqual(len(got), 1)
        self.assertTrue(got[0].startswith('other: vtr_system_pages()'), got)

    def test_a_named_backend_without_a_page_source(self):
        got = self.errors(self.MAKERS[:1])
        self.assertEqual(len(got), 1)
        self.assertTrue(got[0].startswith('memory-windows: vtr_system_pages()'), got)

    def test_a_page_source_outside_hal(self):
        got = self.errors(['libraries/core/memory-linux', self.MAKERS[1]])
        self.assertEqual(len(got), 1)
        self.assertIn('it goes in hal/', got[0])

    def test_the_library_is_portable_and_the_backend_hosted_and_built_on_it(self):
        self.assertIn('no portable library',
                      self.errors(memory={'kind': 'hosted', 'deps': []})[0])
        for wrong in ({'kind': 'machine', 'deps': ['memory']}, {'kind': 'hosted', 'deps': []}):
            with self.subTest(wrong):
                self.assertIn('hosted component', self.errors(**{'memory-linux': wrong})[0])

    def test_the_callers_are_read_from_the_cmake_files(self):
        with tree({'hal/linux/a/CMakeLists.txt': 'vtr_system_pages(SOURCES a.cpp)\n',
                   'hal/linux/b/CMakeLists.txt': '# vtr_system_pages(SOURCES b.cpp)\n'}) as root:
            self.assertEqual(check_deps.system_page_makers(root), ['hal/linux/a'])


class Tree(unittest.TestCase):
    def test_the_tree_matches_its_ratchet(self):
        root = check_deps.ROOT
        if not os.path.isdir(os.path.join(root, '.git')) and not os.path.isfile(
                os.path.join(root, '.git')):
            self.skipTest('not a checkout')
        self.assertEqual(check_deps.check_foreign_includes(root), [])


if __name__ == '__main__':
    unittest.main()
