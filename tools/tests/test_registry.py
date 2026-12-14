"""tools/registry.py: the symbol namespace a component's headers give it."""
import importlib.util
from pathlib import Path
import tempfile
import unittest

_TOOL = Path(__file__).resolve().parents[1] / 'registry.py'
_spec = importlib.util.spec_from_file_location('vtr_registry_tool', _TOOL)
registry = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(registry)


def namespace_of(files):
    with tempfile.TemporaryDirectory() as d:
        for path, text in files.items():
            p = Path(d) / path
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(text)
        return registry.namespace_of(d)


class NamespaceOf(unittest.TestCase):
    def test_the_namespaces_the_headers_and_sources_open(self):
        self.assertEqual(namespace_of({'include/vtr/a/a.hpp': 'namespace vtr::a {\n}\n',
                                       'src/b.cpp': 'namespace vtr::b {\n}\n'}),
                         r'vtr::(a|b)::')

    def test_a_testing_header_in_another_namespace_does_not_count(self):
        self.assertEqual(namespace_of({'include/vtr/sim/world.hpp': 'namespace vtr::sim {\n}\n',
                                       'include/vtr/net/testing/n.hpp':
                                           'namespace vtr::net::testing {\n}\n'}),
                         r'vtr::sim::')

    def test_testing_headers_count_when_nothing_else_opens_one(self):
        self.assertEqual(namespace_of({'include/vtr/coro/task.hpp': 'namespace vtr {\n}\n',
                                       'include/vtr/coro/testing/t.hpp':
                                           'namespace vtr::testing {\n}\n'}),
                         r'vtr::testing::')

    def test_detail_namespaces_and_none_at_all(self):
        self.assertEqual(namespace_of({'src/p.cpp': 'namespace vtr::printf_detail {\n}\n'}), None)


if __name__ == '__main__':
    unittest.main()
