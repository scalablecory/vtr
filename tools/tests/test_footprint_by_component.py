"""tools/footprint/by_component.py: which component a symbol counts for, and what
`footprint.py diff --symbols --by-component` prints. Mutations:
tools/tests/footprint_mutations.json."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'footprint'))
import by_component  # noqa: E402
import footprint  # noqa: E402

OWNED = {'http': {'http'}, 'tcp': {'tcp'}, 'net': {'netstack', 'net-linux'}}
CODE = """namespace vtr::tcp { struct stream {}; }
namespace vtr::http { int table[%d] = {1}; template <class T> int serve(T&) { return 1; } }
namespace vtr::tcp { int open(stream& s) { return vtr::http::serve(s); } }
"""


class ByComponent(unittest.TestCase):
    def of(self, name):
        return by_component.component_of(footprint.fold(name), OWNED)

    def test_a_symbol_counts_for_the_namespace_of_its_own_name(self):
        for name, expected in (
                ('vtr::http::server<vtr::tcp::stream>::run(vtr::tcp::stream&)', 'http'),
                ('vtr::tcp::state vtr::http::read<int>(vtr::tcp::stream&)', 'http'),
                ('decltype(vtr::tcp::f((int)0)) vtr::http::g<int>(int)', 'http'),
                ('vtr::http::serve(vtr::tcp::stream) (.resume)', 'http'),
                ('vtr::http::f(vtr::http::f(int)::_ZN1f.Frame*) (.actor)', 'http'),
                ('vtable for vtr::http::page', 'http'),
                ('vtr::http::(anonymous namespace)::table', 'http'),
                ('vtr::http::page::operator bool() const', 'http'),
                ('vtr::http::page::operator()(vtr::tcp::stream) const', 'http'),
                ('bool vtr::http::operator==<int>(vtr::tcp::port, int)', 'http'),
                ('vtr::net::send()', 'vtr::net (net-linux, netstack)'),
                ('vtr::raise<vtr::tcp::x>(int)', by_component.ITSELF),
                ('vtr::https()', by_component.ITSELF),
                ('std::vector<vtr::http::page>::push_back()', by_component.LIBRARY),
                ('shop::store::place(vtr::http::page&)', 'shop::'),
                ('(anonymous namespace)::f(vtr::http::page&)', by_component.OTHERS),
                ('memcpy', by_component.OTHERS), ('main', by_component.OTHERS),
                ('.Lswitch.table.vtr::http::f()', by_component.OTHERS)):
            self.assertEqual(self.of(name), expected, name)

    def test_what_is_printed(self):
        before = [('vtr::http::a()', 10), ('vtr::http::b()', 5), ('vtr::tcp::c()', 7),
                  ('memcpy', 9), ('std::terminate()', 3)]
        after = [('vtr::http::a()', 30), ('vtr::tcp::c()', 4), ('vtr::tcp::d()', 3),
                 ('memcpy', 9), ('std::terminate()', 103)]
        self.assertEqual(by_component.lines(before, after, OWNED, footprint.fold), [
            'by component: 3 of 4 differ',
            '    +100        3 -> 103      the C++ library, 1 -> 1 symbols',
            '     +15       15 -> 30       http, 2 -> 1 symbols',
            '      +0        7 -> 7        tcp, 1 -> 2 symbols',
            '    +115       34 -> 149      all, 5 -> 5 symbols'])

    def test_a_header_set_has_what_no_component_opens(self):
        with tempfile.TemporaryDirectory() as tmp:
            Path(tmp, 'host/include').mkdir(parents=True)
            Path(tmp, 'host/include/a.hpp').write_text(
                'namespace vtr::host {}\nnamespace vtr::http {}\n')
            registry = types.SimpleNamespace(
                ROOT=Path(tmp), owners=lambda: {'http': {Path('/x/libraries/net/http')}},
                header_sets=lambda: ('a-host',), header_set=lambda _: ('host', 'x'))
            self.assertEqual(by_component.owners(registry),
                             {'http': {'http'}, 'host': {'a-host'}})
        tree = by_component.owners(footprint.registry)
        self.assertEqual((tree['http'], tree['web_host']), ({'http'}, {'web-host'}))

    def main(self, *argv):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            return footprint.main(list(argv)), out.getvalue().splitlines()

    def test_two_builds(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp, 'x.cpp')
            for name, places in ('a', 1), ('b', 51):
                source.write_text(CODE % places)
                subprocess.run(['/usr/bin/clang++-20', '-std=c++23', '-O0', '-c', source, '-o',
                                Path(tmp, name)], check=True)
            files = 'diff', tmp + '/a', tmp + '/b', '--symbols', '--by-component'
            for more in (), ('--by-function',):
                status, out = self.main(*files, *more)
                self.assertEqual(status, 0, out)
                self.assertEqual(out[-3], 'by component: 1 of 2 differ')
                self.assertRegex(out[-2], r'^    \+200 +\d+ -> \d+ +http, 2 -> 2 symbols$')
                self.assertRegex(out[-1], r'^    \+200 +\d+ -> \d+ +all, 3 -> 3 symbols$')
            # Of the names that are asked for alone, like the lines above them.
            self.assertEqual(self.main(*files, '--match', 'table')[1][-1],
                             '    +200        4 -> 204      all, 1 -> 1 symbols')
            self.assertEqual(self.main(*files, '--ignore', 'table')[1][-2],
                             'by component: 0 of 2 differ')
            status, out = self.main(*files, '--match', 'nothing')
            self.assertEqual((status, out[-1]), (
                2, "symbols: --match 'nothing' finds none in either build"))

    def test_it_goes_with_symbols(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            footprint.main(['diff', 'a', 'b', '--by-component'])

    def test_it_reaches_the_diff_of_a_target(self):
        with mock.patch.object(footprint, 'base_diff', return_value=[]) as base:
            footprint.main(['diff', '--symbols', 'one', '--by-component'])
        self.assertIs(base.call_args.kwargs['compare'].func, footprint.with_components)


if __name__ == '__main__':
    unittest.main()
