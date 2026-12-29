"""tools/registry.py: the symbol namespace a component's headers give it."""
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest

for _d in ('check-deps', 'lint', '.'):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / _d))
import check  # noqa: E402
import check_deps  # noqa: E402
import gate  # noqa: E402
import own_tests  # noqa: E402
import source_lint  # noqa: E402

_TOOL = Path(__file__).resolve().parents[1] / 'registry.py'
_spec = importlib.util.spec_from_file_location('vtr_registry_tool', _TOOL)
registry = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(registry)


def namespace_of(files, others=None):
    """namespace_of() of a component libraries/io/me holding FILES, in a tree where
    libraries/net/other holds OTHERS (its CMakeLists.txt included)."""
    with tempfile.TemporaryDirectory() as root:
        for base, content in (('libraries/io/me', files), ('libraries/net/other', others)):
            if content is None:
                continue
            for path, text in dict(content, **{'CMakeLists.txt': ''}).items():
                p = Path(root) / base / path
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(text)
        return registry.namespace_of(Path(root) / 'libraries/io/me', registry.owners(root))


NETSTACK = {'include/vtr/net/stack.hpp': 'namespace vtr::net {\n}\n'}


class NamespaceOf(unittest.TestCase):
    def test_the_namespaces_the_headers_and_sources_open(self):
        self.assertEqual(namespace_of({'include/vtr/a/a.hpp': 'namespace vtr::a {\n}\n',
                                       'src/b.cpp': 'namespace vtr::b {\n}\n'}),
                         r'vtr::(a|b)::')

    def test_a_testing_header_in_another_components_namespace_does_not_count(self):
        self.assertEqual(namespace_of({'include/vtr/sim/world.hpp': 'namespace vtr::sim {\n}\n',
                                       'include/vtr/net/testing/n.hpp':
                                           'namespace vtr::net::testing {\n}\n'}, NETSTACK),
                         r'vtr::sim::')

    def test_a_testing_header_in_a_namespace_no_other_component_owns_counts(self):
        # Once dropped whenever the component opened any other namespace: then a namespace
        # opened only in a testing header went untracked by the footprint gates.
        self.assertEqual(namespace_of({'include/vtr/sim/world.hpp': 'namespace vtr::sim {\n}\n',
                                       'include/vtr/sim/testing/n.hpp':
                                           'namespace vtr::simtest {\n}\n'}, NETSTACK),
                         r'vtr::(sim|simtest)::')

    def test_another_components_testing_header_owns_nothing(self):
        other = {'include/vtr/net/testing/n.hpp': 'namespace vtr::net::testing {\n}\n'}
        self.assertEqual(namespace_of({'include/vtr/sim/world.hpp': 'namespace vtr::sim {\n}\n',
                                       'include/vtr/sim/testing/n.hpp':
                                           'namespace vtr::net::testing {\n}\n'}, other),
                         r'vtr::(net|sim)::')

    def test_testing_headers_count_when_nothing_else_opens_one(self):
        self.assertEqual(namespace_of({'include/vtr/coro/task.hpp': 'namespace vtr {\n}\n',
                                       'include/vtr/coro/testing/t.hpp':
                                           'namespace vtr::testing {\n}\n'}),
                         r'vtr::testing::')

    def test_a_type_of_another_component_declared_ahead_owns_nothing(self):
        def guest(body, rest='namespace vtr::guest {\n}\n'):
            return namespace_of({'include/vtr/guest.hpp':
                                 'namespace vtr::exec {%s}  // namespace\n%s' % (body, rest)})
        for ahead in ('\nclass open_scope;\n', ' struct a; enum class b : int; ',
                      '\n// Of executor.\ntemplate <class T, int N>\nclass q; /* x\n */\n'):
            self.assertEqual(guest(ahead), r'vtr::guest::', ahead)
        for own in ('\nclass a;\nclass b {};\n', '\nclass a;\nvoid f(a&);\n', '\n', '\nint x;\n'):
            self.assertEqual(guest(own), r'vtr::(exec|guest)::', own)
        # Declared ahead in one place and opened in another: it is the component's.
        self.assertEqual(guest('\nclass a;\n', 'namespace vtr::exec {\nclass a {};\n}\n'),
                         r'vtr::exec::')

    def test_detail_namespaces_and_none_at_all(self):
        self.assertEqual(namespace_of({'src/p.cpp': 'namespace vtr::printf_detail {\n}\n'}), None)

    def test_owners_maps_each_namespace_to_every_component_opening_it(self):
        with tempfile.TemporaryDirectory() as root:
            files = {'hal/dev/src/d.cpp': 'namespace vtr::dev {\n}\n',
                     'platforms/b/include/vtr/b/b.hpp': 'namespace vtr::dev {\n}\n',
                     'platforms/b/include/vtr/b/testing/t.hpp': 'namespace vtr::t {\n}\n',
                     'examples/app/app/main.cpp': 'namespace vtr::app {\n}\n',
                     'tools/x/src/x.cpp': 'namespace vtr::x {\n}\n'}
            for path, text in files.items():
                p = Path(root) / path
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(text)
            for d in ('hal/dev', 'platforms/b', 'examples/app', 'tools/x'):
                (Path(root) / d / 'CMakeLists.txt').write_text('')
            self.assertEqual(registry.owners(root), {'dev': {(Path(root) / 'hal/dev').resolve(),
                                                             (Path(root) / 'platforms/b').resolve()}})

    def test_a_program_of_the_benchmark_suite_is_a_component(self):
        with tempfile.TemporaryDirectory() as root:
            where = Path(root) / 'benchmarks/suite/tool'
            where.mkdir(parents=True)
            (where / 'CMakeLists.txt').write_text('')
            path = 'benchmarks/suite/tool'
            self.assertEqual(gate.component_of(path + '/a.hpp', root), ('tool', path))
            self.assertIsNone(gate.component_of('benchmarks/suite/contract.md', root))
            self.assertEqual(check.component_dir('tool', root), path)
            self.assertEqual(own_tests.components(root), {'tool': path})
            self.assertEqual(check_deps.unit_dirs(root), [path])
        self.assertTrue(source_lint.lintable('benchmarks/suite/tool/a.hpp'))
        self.assertTrue('benchmarks/suite/tool/a.hpp'.startswith(check.SOURCE_DIRS))

    def test_the_trees_owners_are_read_once(self):
        self.assertIs(registry.owners(), registry.owners())
        self.assertIn('net', registry.owners())


if __name__ == '__main__':
    unittest.main()
