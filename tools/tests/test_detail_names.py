"""tools/lint/detail_names.py: one name in the `detail` namespace of two components, on a tree of
the test's own. Mutations: detail_names_mutations.json."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'lint'))
import detail_names  # noqa: E402

CLIENT = 'libraries/net/web-client/include/vtr/web/detail/wire.hpp'
SERVER = 'libraries/net/web-server/include/vtr/web/serving.hpp'
OPEN, SHUT = 'namespace vtr::web::detail {\n', '} // namespace vtr::web::detail\n'


class Names(unittest.TestCase):
    def check(self, one, other, first=CLIENT, second=SERVER):
        """(exit status, the lines) for two headers with these texts."""
        with tempfile.TemporaryDirectory() as root:
            for path, text in ((first, one), (second, other)):
                p = Path(root, path)
                p.parent.mkdir(parents=True)
                p.write_text('// what it is, in detail\n' + text)
            with contextlib.redirect_stdout(io.StringIO()) as out:
                status = detail_names.main([root])
        return status, out.getvalue().splitlines()

    def same(self, one, other, **where):
        return self.check(OPEN + one + SHUT, OPEN + other + SHUT, **where)[0]

    def test_a_class_in_each_is_named_with_both_places(self):
        status, out = self.check(
            OPEN + 'template <class S>\nstruct line { int n; };\n' + SHUT,
            'namespace vtr::web {\nnamespace detail {\nint x();\nclass line { int m; };\n}\n}\n')
        self.assertEqual(status, 1)
        self.assertEqual(out, [
            'vtr::web::detail::line is in 2 components, so a program with them does not compile, '
            'or gets either in silence; rename one: %s:3, %s:5' % (CLIENT, SERVER),
            'detail_names: 1 of 2 names in a detail namespace are in two components (2 public '
            'headers)'])

    def test_functions_values_and_what_one_only_declares(self):
        self.assertEqual(self.same('inline int f(int a) { return a; }\n', 'int f(int);\n'), 1)
        self.assertEqual(self.same('inline constexpr int most = 3;\n', 'void most(int a);\n'), 1)
        self.assertEqual(self.same('using line = int;\n', 'struct line { int n; };\n'), 1)

    def test_a_function_with_another_number_of_parameters_is_another(self):
        self.assertEqual(self.same('template <class S>\nconstexpr auto f() { return 0; }\n',
                                   'int f(int a, int b);\n'), 0)
        self.assertEqual(self.same('int f();\nint f(int a, int b);\n', 'int f(int a, int c);\n'), 1)

    def test_what_is_no_clash(self):
        plain = 'struct line { int n; };\n'
        for one, other in ((OPEN + plain + SHUT, 'namespace vtr::web {\n' + plain + '}\n'),
                           (OPEN + plain + SHUT, 'namespace vtr::tls::detail {\n' + plain + '}\n'),
                           ('namespace vtr::web {\n' + plain + '}\n',) * 2,  # not in detail
                           (OPEN + plain + SHUT, OPEN + 'struct row { int line(int); };\n' + SHUT),
                           (OPEN + plain + SHUT, OPEN + 'struct line;\n' + SHUT)):
            self.assertEqual(self.check(one, other)[0], 0, other)
        self.assertEqual(self.same(plain, plain, second=CLIENT.replace('wire', 'other').replace(
            'detail/', 'more/')), 0)  # one component
        twins = {'first': 'hal/linux/net-linux/include/vtr/net/a.hpp',
                 'second': 'hal/windows/net-windows/include/vtr/net/a.hpp'}
        self.assertEqual(self.same(plain, plain, **twins), 0)
        twins['second'] = 'hal/windows/log-windows/include/vtr/net/a.hpp'
        self.assertEqual(self.same(plain, plain, **twins), 1)


if __name__ == '__main__':
    unittest.main()
