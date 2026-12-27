"""tools/lint/source_lint.py: the source checks of `check.py lint` (phase 13h B3, B4, B9,
B14, B15, B16) and the ratchet that holds their backlog. Every test works on text in memory
or in a temporary directory: no build, and git only in a repository of the test's own."""
import contextlib
import io
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'lint'))
import cxx  # noqa: E402
import size_check  # noqa: E402
import source_lint as sl  # noqa: E402

HEADER = 'libraries/net/x/include/vtr/x/x.hpp'
SOURCE = 'libraries/net/x/src/x.cpp'
TEST = 'libraries/net/x/tests/x_test.cpp'
NO_SIZE = ({}, {})
# A header comment and a first declaration, so the next line's declaration does not take
# the header comment as its own.
PREAMBLE = '// The header.\n#pragma once\nint first;\n'


def fails(path, text, checks, ratchet=None, size=NO_SIZE):
    """[(line, check, message)] of one file."""
    return [(line, check, message) for _, line, check, message in
            sl.hold(path, text, ratchet or {}, checks, size)]


def messages(path, text, checks, ratchet=None, size=NO_SIZE):
    return [m for _, _, m in fails(path, text, checks, ratchet, size)]


def body(n, line='  x += 1;'):
    return '\n'.join([line] * n)


class Size(unittest.TestCase):
    """B3: the size rule fails on growth and on stale entries."""

    BIG = 'int a;\n' * 1200

    def test_an_unlisted_outlier_fails(self):
        self.assertEqual(messages(SOURCE, self.BIG, ('size',)),
                         ['file %s: 1200 lines, over the limit of 1000' % SOURCE])

    def test_a_listed_outlier_at_its_size_passes(self):
        self.assertEqual(fails(SOURCE, self.BIG, ('size',), size=({SOURCE: 1200}, {})), [])

    def test_a_listed_outlier_that_grew_fails(self):
        self.assertEqual(messages(SOURCE, self.BIG, ('size',), size=({SOURCE: 1100}, {})),
                         ['file %s: 1200 lines, grown past its recorded 1100' % SOURCE])

    def test_an_entry_back_under_the_limit_is_stale(self):
        got = messages(SOURCE, 'int a;\n', ('size',), size=({SOURCE: 1100}, {}))
        self.assertEqual(len(got), 1)
        self.assertIn('no longer over the limit', got[0])

    def test_a_long_function_fails_with_its_line(self):
        text = 'int f() {\n%s\n}\n' % body(160)
        self.assertEqual(fails(SOURCE, text, ('size',)),
                         [(1, 'size', 'function %s:f: 162 lines, over the limit of 150' % SOURCE)])

    def test_a_template_head_with_class_is_not_a_class_scope(self):
        text = ('template <class V>\nint c<V>::f(int a) {\n%s\n}\n'
                'struct s {\n  template <class Body, class Out>\n  int g(Body& b) {\n%s\n  }\n};\n'
                % (body(160), body(160)))
        self.assertEqual([(n, first) for n, first, _ in size_check.functions(text)],
                         [('f', 2), ('g', 166)])

    def test_a_template_template_parameter_is_stripped_whole(self):
        text = 'template <template <class> class C, class T>\nint f(C<T> x) {\n  return 0;\n}\n'
        self.assertEqual([n for n, _, _ in size_check.functions(text)], ['f'])

    def test_a_class_template_stays_a_class_scope(self):
        # The base's `)` ends the head as a function's would: only the key says class.
        text = ('template <class T>\nstruct s : decltype(base()) {\n  int f() {\n    return 0;\n'
                '  }\n};\n')
        self.assertEqual([n for n, _, _ in size_check.functions(text)], ['f'])

    def test_a_test_file_has_the_larger_limit(self):
        self.assertEqual(fails(TEST, self.BIG, ('size',)), [])

    def test_a_listed_file_that_is_gone_fails(self):
        got = size_check.missing(['other.cpp'], ({SOURCE: 1200}, {SOURCE + ':f': 200}))
        self.assertEqual([p for p, _, _ in got], [SOURCE, SOURCE])

    def test_prune_drops_and_lowers_and_never_adds(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / 'libraries').mkdir()
            (root / 'libraries/a.cpp').write_text(self.BIG)
            (root / 'libraries/b.cpp').write_text('int a;\n')
            (root / 'libraries/c.cpp').write_text(self.BIG)
            path = root / 'exceptions.json'
            path.write_text(json.dumps({'files': {'libraries/a.cpp': 1300,
                                                  'libraries/b.cpp': 1100},
                                        'functions': {}}))
            with redirect_stdout(io.StringIO()):
                size_check.prune(str(root), str(path), ['libraries/a.cpp', 'libraries/b.cpp',
                                                        'libraries/c.cpp'])
            self.assertEqual(json.loads(path.read_text())['files'], {'libraries/a.cpp': 1200})

    def test_prune_paths_leaves_other_entries_alone(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            for d in ('libraries/x/src', 'libraries/xy/src', 'hal/z/src'):
                (root / d).mkdir(parents=True)
            (root / 'libraries/x/src/a.cpp').write_text(self.BIG)
            (root / 'libraries/x/src/b.cpp').write_text('int a;\n')
            (root / 'libraries/xy/src/c.cpp').write_text('int a;\n')
            (root / 'hal/z/src/d.cpp').write_text('int a;\n')
            path = root / 'exceptions.json'
            held = {'libraries/x/src/a.cpp': 1300, 'libraries/x/src/b.cpp': 1100,
                    'libraries/xy/src/c.cpp': 1100, 'hal/z/src/d.cpp': 1100,
                    'hal/z/src/gone.cpp': 1100}
            path.write_text(json.dumps({'files': held, 'functions': {
                'libraries/x/src/b.cpp:f': 200, 'hal/z/src/d.cpp:g': 200}}))
            # A file outside the paths is not read (this one cannot be).
            tracked = [p for p in held if p != 'hal/z/src/gone.cpp'] + ['hal/unreadable.cpp']
            with redirect_stdout(io.StringIO()):
                size_check.prune(str(root), str(path), tracked, only=['libraries/x'])
            data = json.loads(path.read_text())
            self.assertEqual(data['files'], {'libraries/x/src/a.cpp': 1200,
                                             'libraries/xy/src/c.cpp': 1100,
                                             'hal/z/src/d.cpp': 1100, 'hal/z/src/gone.cpp': 1100})
            self.assertEqual(data['functions'], {'hal/z/src/d.cpp:g': 200})

    def test_prune_is_refused_while_a_source_is_untracked(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            subprocess.run(['git', 'init', '-q'], cwd=root, check=True)
            (root / 'libraries').mkdir()
            (root / '.gitignore').write_text('made.cpp\n')
            (root / 'libraries/new.cpp').write_text(self.BIG)
            (root / 'libraries/made.cpp').write_text('')  # git ignores it: no source of the tree
            sizes, ratchet = root / 'exceptions.json', root / 'ratchet.json'
            sizes.write_text(json.dumps({'files': {'libraries/new.cpp': 1300},
                                         'functions': {}}))
            ratchet.write_text(json.dumps({'history': {'libraries/new.cpp': ['a']}}))
            before = sizes.read_text(), ratchet.read_text()

            def pruned(tool, path, **how):
                with redirect_stdout(io.StringIO()) as out:
                    return tool.prune(str(root), str(path), **how), out.getvalue()
            for tool, path in ((size_check, sizes), (sl, ratchet)):
                status, out = pruned(tool, path)
                self.assertEqual(status, 1)
                self.assertIn('git does not have 1 source(s)', out)
                self.assertIn('libraries/new.cpp', out)
            self.assertEqual((sizes.read_text(), ratchet.read_text()), before)
            # Of a part of the tree that has none, the prune goes on.
            self.assertEqual(pruned(size_check, sizes, only=['hal'])[0], 0)
            subprocess.run(['git', 'add', '-A'], cwd=root, check=True)
            for tool, path in ((size_check, sizes), (sl, ratchet)):
                self.assertEqual(pruned(tool, path)[0], 0)
            self.assertEqual(json.loads(sizes.read_text())['files'], {'libraries/new.cpp': 1200})

    def test_prune_paths_from_the_command_line(self):
        from unittest import mock
        with mock.patch.object(size_check, 'prune', return_value=0) as prune, \
                mock.patch.object(sys, 'argv', ['size_check.py', '--prune', '--paths', 'a/',
                                                'b.cpp']):
            self.assertEqual(size_check.main(), 0)
        prune.assert_called_once_with(only=['a/', 'b.cpp'])
        with mock.patch.object(size_check, 'prune', return_value=0) as prune, \
                mock.patch.object(sys, 'argv', ['size_check.py', '--prune', '--paths']), \
                redirect_stdout(io.StringIO()):
            self.assertEqual(size_check.main(), 2)
        prune.assert_not_called()

    def test_under(self):
        self.assertTrue(size_check.under('libraries/x/a.cpp', ['libraries/x/']))
        self.assertTrue(size_check.under('libraries/x/a.cpp', ['libraries/x/a.cpp']))
        self.assertFalse(size_check.under('libraries/xy/a.cpp', ['libraries/x']))


    def test_record_refuses_a_list_with_entries(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / 'exceptions.json'
            held = {'files': {'libraries/a.cpp': 1200}, 'functions': {}}
            path.write_text(json.dumps(held))
            with redirect_stdout(io.StringIO()):
                self.assertEqual(size_check.record(tmp, str(path)), 1)
            self.assertEqual(json.loads(path.read_text()), held)


class Requires(unittest.TestCase):
    """A function with a requires-clause has a body like any other, and what follows it is
    read: the body is no initializer that runs to the next `;`."""

    def seen(self, before, after=''):
        """The declarations of a class whose one member function is written `before` its
        body, and functions()'s names and lines for it."""
        text = ('class c {\npublic:\n%s\n  {\n    run(a);\n  }\nprivate:\n  int kept_;\n};\n%s'
                % (before, after))
        return ([(d.name, d.public, d.body) for d in cxx.Source(text).declarations()][1:],
                size_check.functions(text))

    def test_the_access_label_after_the_body_is_read(self):
        for clause in ('void f(int a) requires X', 'void f(int a) const noexcept requires X<T>',
                       'void f(int a) && requires (N > 1) && X<T, (N >= 2)>',
                       'auto f(int a) -> int requires X || Y<T>',
                       'template <class T>\n  void f(int a) requires std::same_as<T, char>',
                       'void f(int a) requires requires(T t) { t.x(); }',
                       'void f(int a) requires requires { typename T::x; g(1); }',
                       'void f(int a) requires X && requires(T t) { t.x(); { t.y() } -> Z; }',
                       'template <class T>\n    requires requires(T t) { t.x(); }\n  void f(int a)',
                       'template <class T>\n    requires (X<T> || requires { T::x(); })\n'
                       '  void f(int a)',
                       'template <class T>\n    requires X<T>\n  void f(int a) requires Y<T>',
                       'void f(int a) requires (X<T>)', 'void f(int a) && requires (X<T>)'):
            decls, functions = self.seen('  ' + clause)
            self.assertEqual(decls, [('f', True, True), ('kept_', False, False)], clause)
            first = 4 + clause.count('\n')
            self.assertEqual(functions, [('f', first, first + 2)], clause)

    def test_a_constructor_keeps_its_initializers(self):
        for clause in ('c(int a) requires X : kept_{a}', 'c(int a) requires X<n::T>\n : kept_(a)',
                       'c(int a) requires requires(T t) { t.x(); } : kept_{a}'):
            decls, functions = self.seen('  ' + clause)
            self.assertEqual(decls, [('c', True, True), ('kept_', False, False)], clause)
            self.assertEqual([n for n, _, _ in functions], ['c'], clause)

    def test_a_concept_is_no_function(self):
        text = ('template <class T>\nconcept a = requires(T t) { t.x(); t.y(); };\n'
                'template <class T>\nconcept b = a<T> && requires(T t) {\n  t.z();\n};\n'
                'int f() {\n  return 0;\n}\n')
        self.assertEqual(size_check.functions(text), [('f', 7, 9)])
        self.assertEqual([(d.kind, d.name) for d in cxx.Source(text).declarations()],
                         [('concept', 'a'), ('concept', 'b'), ('function', 'f')])

    def test_a_declaration_with_a_requires_body_has_none_of_its_own(self):
        text = 'class c {\n  void f() requires requires(T t) { t.x(); };\n  int b_;\n};\n'
        self.assertEqual([(d.name, d.body) for d in cxx.Source(text).declarations()][1:],
                         [('f', False), ('b_', False)])


class History(unittest.TestCase):
    """B4: no review id, phase or date in a comment or a test name."""

    def check(self, text, path=SOURCE):
        return messages(path, text, ('history',))

    def test_a_review_id_in_a_comment_fails(self):
        self.assertEqual(self.check('// A guard word (review RV-6).\nint a;\n'),
                         ['cites RV-6'])

    def test_compound_ids_fail(self):
        self.assertEqual(self.check('/* P13BU-11 and C-G4 */\n'), ['cites P13BU-11', 'cites C-G4'])

    def test_a_phase_fails(self):
        self.assertEqual(self.check('// left to phase 13f\n'), ['cites phase 13f'])

    def test_a_project_date_fails(self):
        self.assertEqual(self.check('// since 2026-12-13\n'), ['cites 2026-12-13'])

    def test_a_review_by_milestone_fails(self):
        self.assertEqual(self.check('// the M3 review found it\n'), ['cites M3 review'])

    def test_allowed_names_pass(self):
        text = ('// decision 0093; RFC 9293 3.10.7.4 (MUST-37, SHLD-3); SHA-256, UTF-8, P-256;\n'
                '// FIN-WAIT-1; the NTP era ends 2036-02-07; ISO-8601\n')
        self.assertEqual(self.check(text), [])

    def test_an_id_in_code_or_a_string_passes(self):
        self.assertEqual(self.check('const char* s = "CA-4"; int phase = 2;\n'), [])

    def test_a_test_name_fails(self):
        self.assertEqual(self.check('TEST_CASE("tcp: " "keeps a FIN (P9R-17)") {\n}\n', TEST),
                         ['cites P9R-17'])

    def test_a_cmake_comment_fails_and_a_string_does_not(self):
        text = 'set(X "a # CA-4")  # see CA-3\n# phase 9 left it\n'
        self.assertEqual(self.check(text, 'libraries/net/x/CMakeLists.txt'),
                         ['cites CA-3', 'cites phase 9'])

    def test_a_held_finding_passes_and_a_new_one_fails(self):
        ratchet = {'history': {SOURCE: ['comment: RV-6']}}
        text = '// (review RV-6)\n// (review RV-6)\n'
        self.assertEqual(fails(SOURCE, text, ('history',), ratchet),
                         [(2, 'history', 'cites RV-6')])

    def test_a_held_finding_that_is_gone_is_stale(self):
        ratchet = {'history': {SOURCE: ['comment: RV-6']}}
        got = messages(SOURCE, '// the rule itself\n', ('history',), ratchet)
        self.assertEqual(len(got), 1)
        self.assertIn('"comment: RV-6" is fixed', got[0])


class HeaderComment(unittest.TestCase):
    """B9: a public header opens with a comment."""

    def test_a_header_without_one_fails(self):
        self.assertEqual(messages(HEADER, '#pragma once\n#include <x>\nint f();\n',
                                  ('header-comment',)), ['does not open with a comment'])

    def test_a_comment_after_the_includes_passes(self):
        text = '#pragma once\n#include <x>\n// What x is.\nint f();\n'
        self.assertEqual(fails(HEADER, text, ('header-comment',)), [])

    def test_detail_and_sources_are_exempt(self):
        text = '#pragma once\nint f();\n'
        self.assertEqual(fails('libraries/net/x/include/vtr/x/detail/a.hpp', text,
                               ('header-comment',)), [])
        self.assertEqual(fails(SOURCE, text, ('header-comment',)), [])


class TypeComment(unittest.TestCase):
    """B9: every public type with a body has a comment."""

    def check(self, text, path=HEADER):
        return messages(path, PREAMBLE + text, ('type-comment',))

    def test_an_undocumented_struct_fails(self):
        self.assertEqual(self.check('struct limits {\n  int a;\n};\n'),
                         ['`limits` has no comment'])

    def test_a_comment_above_or_trailing_passes(self):
        text = ('// What it is.\n\nstruct limits {\n  int a;\n};\n'
                'enum class mode { a, b }; // what it selects\n')
        self.assertEqual(self.check(text), [])

    def test_a_nested_public_type_is_named_with_its_class(self):
        text = '// x\nclass outer {\npublic:\n  struct inner {\n    int a;\n  };\n};\n'
        self.assertEqual(self.check(text), ['`outer::inner` has no comment'])

    def test_an_attribute_macro_before_the_name_is_skipped(self):
        text = ('// x\nclass [[nodiscard]] VTR_ELIDABLE outer {\npublic:\n  struct inner {\n'
                '    int a;\n  };\n};\n')
        self.assertEqual(self.check(text), ['`outer::inner` has no comment'])

    def test_private_and_detail_types_and_empty_tags_are_exempt(self):
        text = ('// x\nclass outer {\n  struct hidden {\n    int a;\n  };\n};\n'
                'namespace detail {\nstruct helper {\n  int a;\n};\n}\n'
                'struct tag {};\nstruct reg : base<0x10> {};\n')
        self.assertEqual(self.check(text), [])

    def test_an_undocumented_concept_fails(self):
        text = 'template <class T>\nconcept sink = requires(T t) { t.put(); };\n'
        self.assertEqual(self.check(text), ['`sink` has no comment'])

    def test_a_template_line_belongs_to_the_type(self):
        text = '// A ring of N.\ntemplate <std::size_t N>\nclass ring {\n  int a;\n};\n'
        self.assertEqual(self.check(text), [])


class HeaderBodies(unittest.TestCase):
    """B14: a public header over 400 non-blank lines, half in bodies, fails unless listed."""

    BODIES = '// x\n' + '\n'.join('inline int f%d() {\n  g();\n  g();\n  return %d;\n}' % (k, k)
                                  for k in range(100)) + '\n'
    DECLS = '// x\n' + '\n'.join('int f%d();' % k for k in range(500)) + '\n'

    def test_an_unlisted_header_of_bodies_fails(self):
        got = messages(HEADER, self.BODIES, ('header-bodies',))
        self.assertEqual(len(got), 1)
        self.assertIn('501 non-blank lines, 59% in function bodies', got[0])

    def test_a_header_of_declarations_passes(self):
        self.assertEqual(fails(HEADER, self.DECLS, ('header-bodies',)), [])

    def test_a_header_under_half_bodies_passes(self):
        text = self.BODIES + '\n'.join('int g%d();' % k for k in range(150)) + '\n'
        self.assertEqual(fails(HEADER, text, ('header-bodies',)), [])

    def test_a_listed_header_may_not_grow(self):
        ratchet = {'header-bodies': {HEADER: 501}}
        self.assertEqual(fails(HEADER, self.BODIES, ('header-bodies',), ratchet), [])
        ratchet = {'header-bodies': {HEADER: 500}}
        self.assertIn('grown past its recorded 500',
                      messages(HEADER, self.BODIES, ('header-bodies',), ratchet)[0])

    def test_a_listed_header_that_was_split_is_stale(self):
        ratchet = {'header-bodies': {HEADER: 501}}
        self.assertIn('no longer over the limit',
                      messages(HEADER, self.DECLS, ('header-bodies',), ratchet)[0])

    def test_sources_and_detail_headers_are_exempt(self):
        self.assertEqual(fails('libraries/net/x/include/vtr/x/detail/a.hpp', self.BODIES,
                               ('header-bodies',)), [])


class HeaderBodiesShare(unittest.TestCase):
    def test_the_share_counts_body_lines_only(self):
        src = cxx.Source('// x\n\nint f() {\n  return 1;\n}\nint g();\n')
        self.assertEqual(sl.header_bodies(src), (5, 1))


class Stranded(unittest.TestCase):
    """B16: a function's comment left above a type."""

    def check(self, text):
        return messages(HEADER, PREAMBLE + text, ('stranded-comment',))

    def test_a_comment_naming_the_function_below_fails(self):
        text = ('// Builds a client message into `out`.\nstruct request_fields {\n  int a;\n};\n'
                '\nstd::size_t build(std::span<std::byte> out, const request_fields& f);\n')
        got = self.check(text)
        self.assertEqual(len(got), 1)
        self.assertIn('belongs to `build` (line 9)', got[0])

    def test_a_verb_describing_the_type_passes(self):
        text = ('// Appends to a fixed buffer.\nclass writer {\npublic:\n  void append();\n};\n'
                '// Encodes x.\nstruct encoder {\n  int a;\n};\nint encode();\n')
        self.assertEqual(self.check(text), [])

    def test_a_documented_function_passes(self):
        text = ('// Builds a message.\nstruct fields {\n  int a;\n};\n'
                '// Builds a message from fields.\nint build(const fields& f);\n')
        self.assertEqual(self.check(text), [])

    def test_a_plural_naming_the_type_passes(self):
        text = ('// Conflicts the rule covers.\nstruct conflict_rule {\n  int a;\n};\n'
                'bool conflict_rule_holds();\n')
        self.assertEqual(self.check(text), [])

    def test_a_far_function_passes(self):
        text = ('// Builds it.\nstruct fields {\n  int a;\n};\n' + 'int g();\n' * 70 +
                'int build();\n')
        self.assertEqual(self.check(text), [])

    def test_a_function_of_another_class_passes(self):
        text = ('// Builds it.\nstruct fields {\n  int a;\n};\nclass other {\npublic:\n'
                '  int build();\n};\n')
        self.assertEqual(self.check(text), [])

    def test_above_a_using_or_concept_too(self):
        text = '// Parses a header.\nusing header = int;\nint parse_header();\n'
        self.assertEqual(len(self.check(text)), 1)


class ShortName(unittest.TestCase):
    """B15: one-letter names past their reach."""

    def check(self, text, path=HEADER):
        return messages(path, PREAMBLE + text, ('short-name',))

    def test_a_public_parameter_fails(self):
        self.assertEqual(self.check('bool digits(std::string_view s, unsigned& out);\n'),
                         ['parameter `s` of public `digits` has one letter'])

    def test_operators_private_members_and_sources_are_exempt(self):
        text = ('bool operator==(const t& a, const t& b);\n'
                'class c {\n  void f(int x);\n};\n')
        self.assertEqual(self.check(text), [])
        self.assertEqual(self.check('int f(int x);\n', SOURCE), [])

    def test_a_one_letter_member_fails(self):
        self.assertEqual(self.check('// m\nstruct m {\n  int n = 0;\n  int ok{1};\n};\n', SOURCE),
                         ['data member `n` of `m` has one letter'])

    def test_a_long_lived_local_fails(self):
        text = 'int f() {\n  int v = 0;\n%s\n  return v;\n}\n' % body(35, '  g();')
        self.assertEqual(self.check(text, SOURCE),
                         ['local `v` is in use 36 lines after its declaration'])

    def test_a_short_lived_local_and_a_loop_variable_pass(self):
        text = ('int f() {\n  int v = 0;\n  g(v);\n  for (int i = 0; i < 3; ++i) {\n%s\n'
                '    h(i);\n  }\n%s\n  return 0;\n}\n' % (body(35, '    g();'), body(5, '  g();')))
        self.assertEqual(self.check(text, SOURCE), [])

    def test_a_redeclared_letter_starts_again(self):
        text = ('int f() {\n  {\n    int v = 0;\n    g(v);\n  }\n%s\n  {\n    int v = 1;\n'
                '    g(v);\n  }\n}\n' % body(40, '  g();'))
        self.assertEqual(self.check(text, SOURCE), [])

    def test_l_fails_anywhere(self):
        text = 'void f(lease& l) {\n  auto l2 = 0;\n}\nvoid g() {\n  auto l = h();\n}\n'
        self.assertEqual(self.check(text, SOURCE),
                         ['a parameter of `f` is named `l`', 'a local is named `l`'])


class OutName(unittest.TestCase):
    """B15: out-parameters are named out."""

    def check(self, text, path=HEADER):
        return messages(path, PREAMBLE + text, ('out-name',))

    def test_a_scalar_out_parameter_not_named_out_fails(self):
        self.assertEqual(self.check('bool parse(std::string_view text, bool& ok);\n'),
                         ['`bool& ok` of `parse` looks like an out-parameter'])
        self.assertEqual(len(self.check('void get(std::size_t* count);\n')), 1)

    def test_out_names_const_and_buffers_pass(self):
        text = ('bool parse(std::string_view text, unsigned& out);\n'
                'bool parse2(std::string_view text, unsigned& out_value);\n'
                'void put(const int& value);\n'
                'void store(std::byte* p, char* q);\n')
        self.assertEqual(self.check(text), [])


class HeavyInclude(unittest.TestCase):
    """F4: no header under include/ pulls in <memory>, <chrono> and the stream headers."""

    def check(self, text, path=HEADER, ratchet=None):
        return fails(path, PREAMBLE + text, ('heavy-include',), ratchet)

    def test_a_heavy_standard_header_fails_with_its_line(self):
        self.assertEqual(self.check('#include <cstdint>\n#include <memory>\n'),
                         [(5, 'heavy-include', 'includes <memory>')])
        self.assertEqual(len(self.check('# include <chrono>\n#include<ostream>\n')), 2)

    def test_a_detail_header_is_checked_too(self):
        self.assertEqual(len(self.check('#include <format>\n',
                                        'libraries/net/x/include/vtr/x/detail/a.hpp')), 1)

    def test_narrow_headers_sources_and_comments_pass(self):
        self.assertEqual(self.check('#include <tuple>\n#include <memory_resource>\n'
                                    '#include <vtr/x/memory>\n'), [])
        self.assertEqual(self.check('#include <memory>\n', SOURCE), [])
        self.assertEqual(self.check('#include <memory>\n', TEST), [])
        self.assertEqual(self.check('// #include <memory> is not needed\n'
                                    '/*\n#include <thread>\n*/\n'), [])

    def test_a_held_include_passes_until_it_is_removed(self):
        ratchet = {'heavy-include': {HEADER: ['include <memory>']}}
        self.assertEqual(self.check('#include <memory>\n', ratchet=ratchet), [])
        self.assertEqual(len(self.check('', ratchet=ratchet)), 1)


class FindPython(unittest.TestCase):
    """F5: Python is found once, in cmake/vtr.cmake."""

    def test_a_second_find_fails_with_its_line(self):
        text = 'if(VTR_BUILD_TESTS)\n  find_package(Python3 REQUIRED COMPONENTS Interpreter)\n'
        self.assertEqual(fails('libraries/net/x/CMakeLists.txt', text, ('find-python',)),
                         [(2, 'find-python', 'finds Python again (cmake/vtr.cmake finds it '
                           'once for every directory)')])
        self.assertEqual(len(fails('cmake/vtr-native.cmake', 'find_package( Python3)\n',
                                   ('find-python',))), 1)

    def test_vtr_cmake_and_comments_pass(self):
        self.assertEqual(fails('cmake/vtr.cmake', 'find_package(Python3 REQUIRED)\n',
                               ('find-python',)), [])
        self.assertEqual(fails('libraries/net/x/CMakeLists.txt',
                               '# no find_package(Python3) here\nadd_test(NAME a COMMAND '
                               '${Python3_EXECUTABLE} a.py)\n', ('find-python',)), [])

    def test_only_standalone_bootstrap_probe_is_exempt(self):
        text = 'find_package(Python3 REQUIRED COMPONENTS Interpreter)\n'
        self.assertEqual(fails('tools/ci/check-python.cmake', text, ('find-python',)), [])
        self.assertEqual(len(fails('tools/ci/other.cmake', text, ('find-python',))), 1)


class ValueCall(unittest.TestCase):
    """R8: no `.value()` in library code (decision 0096 item 11)."""

    def check(self, text, path=SOURCE, ratchet=None):
        return fails(path, 'int f() {\n' + text + '}\n', ('value-call',), ratchet)

    def test_a_value_call_fails_with_its_line_and_receiver(self):
        self.assertEqual(self.check('  int a = 0;\n  return r.value();\n'),
                         [(3, 'value-call', '`r.value()` may throw a standard exception')])
        self.assertEqual(len(self.check('  return parse(x) . value ( ) + s.value();\n')), 2)

    def test_the_receiver_skips_a_call_or_subscript(self):
        found = sl.scan(SOURCE, 'int f() { return io_.index(a, b).value() + v[k].value(); }\n',
                        ('value-call',))['value-call']
        self.assertEqual([item for _, item, _ in found],
                         ['value() on `index()`', 'value() on `v[]`'])

    def test_value_or_an_argument_comments_and_strings_pass(self):
        self.assertEqual(self.check('  return r.value_or(0) + m.value(3) + values();\n'
                                    '  // r.value() is checked above\n'
                                    '  return s(".value()");\n'), [])

    def test_a_nolint_marked_accessor_passes(self):
        self.assertEqual(self.check('  return i.value(); // NOLINT(value-call): pin index\n'
                                    '  // NOLINTNEXTLINE(misc-x, value-call)\n'
                                    '  return j.value();\n'), [])
        self.assertEqual(len(self.check('  return i.value(); // NOLINT(misc-x)\n')), 1)
        self.assertEqual(len(self.check('  // NOLINT(value-call)\n  return j.value();\n')), 1)

    def test_only_library_code_is_checked(self):
        self.assertEqual(len(self.check('  return r.value();\n', HEADER)), 1)
        self.assertEqual(len(self.check('  return r.value();\n',
                                        'hal/x/include/vtr/x/x.hpp')), 1)
        for path in (TEST, 'libraries/net/x/fuzz/x_fuzz.cpp',
                     'libraries/net/x/benchmarks/x_bench.cpp',
                     'libraries/net/x/examples/x_example.cpp',
                     'libraries/net/x/include/vtr/x/testing/fake.hpp',
                     'platforms/x/src/board.cpp', 'tests/freestanding/probe.cpp',
                     'tools/bench/src/bench.cpp'):
            self.assertEqual(self.check('  return r.value();\n', path), [], path)

    def test_a_held_call_passes_until_it_is_removed(self):
        ratchet = {'value-call': {SOURCE: ['value() on `r`']}}
        self.assertEqual(self.check('  return r.value();\n', ratchet=ratchet), [])
        self.assertEqual(len(self.check('  return r.value() + q.value();\n', ratchet=ratchet)),
                         1)
        self.assertEqual(len(self.check('  return 0;\n', ratchet=ratchet)), 1)


class NoreturnNothrow(unittest.TestCase):
    """No function of the exception runtime is both noreturn and nothrow: GCC's Arm backend
    then saves no callee-saved register, and an exception leaving it restores garbage."""

    RUNTIME = 'libraries/core/cxxabi/src/abi.cpp'

    def check(self, text, path=RUNTIME):
        return fails(path, text, ('noreturn-nothrow',))

    def test_both_fail_with_their_line(self):
        self.assertEqual(self.check('int a;\n[[noreturn]] void f() noexcept;\n'),
                         [(2, 'noreturn-nothrow', 'a noreturn function declared noexcept')])
        self.assertEqual(len(self.check('[[noreturn, gnu::used]] void f(int x)\n'
                                        '    noexcept {\n  g();\n}\n')), 1)
        self.assertEqual(len(self.check('__attribute__((noreturn)) void f() noexcept;\n')), 1)
        self.assertEqual(len(self.check('[[noreturn]] void f() noexcept;\n',
                                        'libraries/core/unwind/include/vtr/unwind/abi.hpp')), 1)

    def test_one_without_the_other_passes(self):
        self.assertEqual(self.check('[[noreturn]] void f();\nvoid g() noexcept;\n'
                                    '[[noreturn]] void h() noexcept(false);\n'), [])
        # The noexcept of the next declaration, past this one's end, is not its own.
        self.assertEqual(self.check('[[noreturn]] void f();\nvoid g() noexcept;\n'
                                    '[[noreturn]] void h() { k(); }\nvoid i() noexcept {}\n'), [])

    def test_a_marked_function_passes(self):
        self.assertEqual(self.check('[[noreturn]] void t() noexcept; // NOLINT(noreturn-nothrow)\n'
                                    '// NOLINTNEXTLINE(noreturn-nothrow)\n'
                                    '[[noreturn]] void u() noexcept;\n'), [])
        self.assertEqual(len(self.check('// NOLINT(noreturn-nothrow)\n'
                                        '[[noreturn]] void u() noexcept;\n')), 1)
        self.assertEqual(len(self.check('[[noreturn]] void u() noexcept; '
                                        '// NOLINTNEXTLINE(noreturn-nothrow)\n')), 1)

    def test_only_the_runtime_is_checked(self):
        for path in (SOURCE, HEADER, 'hal/cortex_m/src/machine.cpp',
                     'libraries/core/cxxabi/tests/cxxabi_runtime_test.cpp'):
            self.assertEqual(self.check('[[noreturn]] void f() noexcept;\n', path), [], path)


class FixedPool(unittest.TestCase):
    """No fixed_buffer_pool in a composition's code: its pools take pages on demand
    (decision 0113 items 7 and 13); simulations and tests may keep one."""

    HOST = 'platforms/web-host/uefi/src/host.cpp'

    def check(self, text, path=HOST):
        return fails(path, text, ('fixed-pool',))

    def test_a_composition_naming_one_fails_with_its_line(self):
        self.assertEqual(self.check('int a;\nfixed_buffer_pool<2048, 8> pool;\n'),
                         [(2, 'fixed-pool', 'a fixed_buffer_pool in a composition: its buffers '
                           'are static, not paged')])
        for path in ('examples/web-app/kernel.cpp', 'examples/web-app/app.hpp',
                     'platforms/web-host/linux/include/vtr/web/app.hpp',
                     'examples/simple/simulate.cpp', 'examples/x/tested.hpp'):
            self.assertEqual(len(self.check('vtr::fixed_buffer_pool<64, 2> p;\n', path)), 1,
                             path)

    def test_a_comment_or_another_name_passes(self):
        self.assertEqual(self.check('// not a fixed_buffer_pool here\n'
                                    'paged_buffer_pool<> pool{2048};\n'
                                    'my_fixed_buffer_pool_t q;\n'), [])

    def test_simulations_tests_and_libraries_pass(self):
        for path in ('examples/web-app/sim/twin.hpp', 'examples/https/sim.cpp',
                     'platforms/rpi-3b/sim_sd.cpp', 'examples/hello-web/tests/x_test.cpp',
                     'platforms/web-host/sim/include/vtr/web/app.hpp',
                     'libraries/io/simulation/include/vtr/net/testing/sim_network.hpp',
                     'hal/virtio/src/net.cpp', SOURCE):
            self.assertEqual(self.check('fixed_buffer_pool<2048, 8> pool;\n', path), [], path)

    def test_a_held_one_passes_until_it_is_removed(self):
        ratchet = {'fixed-pool': {self.HOST: ['fixed_buffer_pool']}}
        self.assertEqual(fails(self.HOST, 'fixed_buffer_pool<2048, 8> a;\n', ('fixed-pool',),
                               ratchet), [])
        self.assertEqual(len(fails(self.HOST, 'paged_buffer_pool<> a{2048};\n', ('fixed-pool',),
                                   ratchet)), 1)


class AnyPanic(unittest.TestCase):
    """A test names the panic that it is about: `panics(` passes for any."""

    IN = 'libraries/x/y/tests/y_test.cpp'

    def found(self, text, path=IN, ratchet=None):
        return [line for line, _, _ in fails(path, text, ('any-panic',), ratchet)]

    def test_a_test_that_any_panic_passes_fails_with_its_line(self):
        text = ('int a;\n  CHECK(testing::panics([] { f(); }));\n'
                '  const bool died = vtr::testing::panics(\n      f);\n  return panics (f);\n')
        self.assertEqual(self.found(text), [2, 3, 5])
        for path in ('tests/web/a_test.cpp', 'hal/x/include/vtr/x/testing/contract.hpp'):
            self.assertEqual(self.found(text, path), [2, 3, 5], path)

    def test_one_that_names_its_panic_or_wants_none_passes(self):
        self.assertEqual(self.found(
            'const auto [died, said] = testing::panics_with([] { f(); });\n'
            'CHECK(!testing::panics([] { f(); }));\nCHECK(! panics(f));\n// not panics(f)\n'
            'CHECK(vm.panics(1));\nbool panics_late(int);\nCHECK(others::panics(f));\n'), [])

    def test_what_is_no_test_passes(self):
        for path in ('tools/testing/include/vtr/testing/panics.hpp', 'hal/x/src/x.cpp'):
            self.assertEqual(self.found('bool panics(F call) {\n', path), [], path)

    def test_the_ones_there_are_pass_and_one_more_does_not(self):
        held = {'any-panic': {self.IN: ['panics(']}}
        self.assertEqual(self.found('CHECK(panics(f));\n', ratchet=held), [])
        self.assertEqual(self.found('CHECK(panics(f));\nCHECK(panics(g));\n', ratchet=held), [2])
        self.assertEqual(len(self.found('CHECK(true);\n', ratchet=held)), 1)


class AwaitOperand(unittest.TestCase):
    """No operand joined after a co_await by &&, ||, ?: or a comma, and no co_await beside
    && or || in a loop condition: GCC 13 and 14 miscompile both
    (research/gcc-coawait-operands.md)."""

    def check(self, text, ratchet=None, path=TEST):
        return fails(path, 'task<void> f() {\n' + text + '}\n', ('await-operand',), ratchet)

    def items(self, text):
        found = sl.scan(TEST, 'task<void> f() {\n' + text + '}\n',
                        ('await-operand',))['await-operand']
        return [item for _, item, _ in found]

    def test_an_operand_after_the_await_fails_with_its_line(self):
        self.assertEqual(self.check('  int a = 0;\n'
                                    '  if (co_await ns::ended(ts, {}) && c.alpn() == "h2")\n'
                                    '    a = 1;\n'),
                         [(3, 'await-operand', 'an operand after `co_await ended()` joined by '
                           '&&: GCC builds its objects before the await')])
        self.assertEqual(self.items('  ok = co_await p->f(x) || stop.requested();\n'
                                    '  r = co_await s.g<int>(1) ? 1 : 0;\n'
                                    '  r = (co_await t, read());\n'
                                    '  r = (co_await t) && b;\n'
                                    '  r = !co_await std::move(t) && b;\n'
                                    '  co_return co_await a[0] && co_await b(c);\n'),
                         ['co_await f() then ||', 'co_await g() then ?:', 'co_await t then comma',
                          'co_await t then &&', 'co_await move() then &&',
                          'co_await a[] then &&', '&& then co_await b()'])

    def test_an_await_that_a_co_return_or_an_if_may_skip_fails(self):
        self.assertEqual(self.items('  co_return c ? co_await a() : co_await b();\n'
                                    '  if (x)\n    co_return x == f(y) && k(co_await a());\n'
                                    '  co_return d ||\n      co_await a();\n'
                                    '  if ((c ? 1 : co_await a()) == 0)\n    step();\n'),
                         ['?: then co_await a()', '?: then co_await b()',
                          '&& then co_await a()', '|| then co_await a()',
                          '?: then co_await a()'])

    def test_an_await_that_gcc_does_skip_passes(self):
        self.assertEqual(self.check('  const int r = c ? co_await a() : co_await b();\n'
                                    '  r = c ? co_await a() : 1;\n'
                                    '  co_return co_await a(x && y, c ? d : e);\n'
                                    '  co_return f(x && y) + co_await a();\n'
                                    '  if (auto s = c ? co_await a() : co_await b(); s)\n'
                                    '    step();\n'
                                    '  if (x && co_await a())\n    step();\n'), [])

    def test_an_await_as_the_range_of_a_for_fails(self):
        self.assertEqual(self.items('  for (auto x : co_await g())\n    step();\n'
                                    '  for (const std::byte b : (co_await g()).bytes())\n'
                                    '    step();\n'),
                         ['for: co_await g()', 'for: co_await g()'])

    def test_a_statement_over_several_lines_fails_at_the_await(self):
        self.assertEqual([line for line, _, _ in self.check('  ok =\n      co_await a(x) &&\n'
                                                           '      co_await b(y);\n')], [3])

    def test_an_await_last_or_alone_passes(self):
        self.assertEqual(self.check(
            '  if (!spd || !co_await enumerate(a, b, {}))\n    co_return;\n'
            '  if (co_await g())\n    r = a && b;\n'
            '  ok = ok && co_await step(1, 2);\n'
            '  const bool v = co_await g(a && b, c ? d : e, {x, y});\n'
            '  if (v && h())\n    co_return;\n'
            '  auto c = co_await s.write(std::move(b), t, i + 1 == n ? o : none);\n'
            '  k(co_await g(), h && i, j ? 1 : 2);\n'
            '  k((co_await g()), h && i);\n'
            '  T x{co_await g(), y || z};\n'
            '  if (auto r = co_await g(); !r && r.error() == e)\n    co_return;\n'
            '  for (auto e = co_await v.next(c); e; e = co_await v.next(c))\n    use(e);\n'
            '  co_await f(x) ;\n'
            '  // co_await f() && g()\n'
            '  s("co_await f() && g()");\n'), [])

    def test_an_operator_co_await_is_not_an_await(self):
        self.assertEqual(self.check('  auto a = std::move(r).operator co_await() && b;\n'),
                         [])
        self.assertEqual(fails(TEST, 'struct t {\n  aw operator co_await() && noexcept;\n'
                               '  aw operator co_await() const& noexcept;\n};\n',
                               ('await-operand',)), [])

    def test_a_loop_condition_with_an_await_beside_and_or_fails_once(self):
        self.assertEqual(self.items('  while (!ended && co_await flush(p) && co_await read(p))'
                                    '\n    step();\n'
                                    '  for (int i = 0; i < n || co_await g(); ++i)\n'
                                    '    step();\n'
                                    '  do {\n    step();\n  } while (x && co_await g());\n'),
                         ['loop: co_await flush() beside &&', 'loop: co_await g() beside ||',
                          'loop: co_await g() beside &&'])

    def test_a_loop_whose_await_is_alone_or_in_the_body_passes(self):
        self.assertEqual(self.check('  while (co_await g(a && b))\n    step();\n'
                                    '  while (x && y)\n    co_await g();\n'
                                    '  for (int i = 0; i < n && !e; ++i)\n    co_await g();\n'
                                    '  for (std::byte x : f(y))\n    co_await g();\n'
                                    '  for (co_await g(); i < n && !e; ++i)\n    step();\n'
                                    '  while (run([&]() { co_await g(); }) && x)\n'
                                    '    step();\n'), [])

    def test_a_held_site_passes_until_it_is_fixed(self):
        ratchet = {'await-operand': {TEST: ['co_await g() then &&']}}
        self.assertEqual(self.check('  r = co_await g() && b;\n', ratchet), [])
        self.assertEqual(len(self.check('  r = co_await g() && b;\n  r = co_await g() && c;\n',
                                        ratchet)), 1)
        self.assertEqual(len(self.check('  r = co_await g();\n', ratchet)), 1)


class CommandLine(unittest.TestCase):
    """An option neither checker knows is refused, not counted as a file; each function
    main() hands work to records its call."""

    def lint(self, *argv):
        out, calls = io.StringIO(), []
        names = ('run', 'prune', 'record', 'record_files', 'print_coverage', 'coverage',
                 'tracked_files')
        with contextlib.ExitStack() as stack:
            for name in names:
                stack.enter_context(mock.patch.object(
                    sl, name, lambda *a, _n=name, **k: calls.append(_n) or []))
            stack.enter_context(redirect_stdout(out))
            return sl.main(list(argv)), calls, out.getvalue()

    def size(self, *argv):
        out, calls = io.StringIO(), []
        with contextlib.ExitStack() as stack:
            for name in ('check', 'missing', 'prune', 'record', 'self_test',
                         'tracked_sources'):
                stack.enter_context(mock.patch.object(
                    size_check, name, lambda *a, _n=name, **k: calls.append(_n) or []))
            stack.enter_context(mock.patch.object(sys, 'argv', ['size_check.py', *argv]))
            stack.enter_context(redirect_stdout(out))
            return size_check.main(), calls, out.getvalue()

    def test_help_in_any_position_prints_the_usage(self):
        for main in (self.lint, self.size):
            for argv in (['--help'], ['a.cpp', '-h'], ['--prune', '--help'],
                         ['--record', '--help']):
                status, calls, out = main(*argv)
                self.assertEqual((status, calls), (0, []), argv)
                self.assertIn(' --prune ', out)

    def test_an_unknown_option_is_refused_and_nothing_is_checked_or_written(self):
        for argv in (['--bogus'], ['a.cpp', '--bogus'], ['a.cpp', '--all'],
                     ['--all', '--bogus'], ['--prune', '--bogus'], ['--prune', 'a.cpp'],
                     ['--record', '--bogus'], ['--coverage', '--bogus'], ['--checks']):
            status, calls, out = self.lint(*argv)
            self.assertEqual((status, calls), (2, []), argv)
            self.assertIn('[FAIL]', out)
        for argv in (['--bogus'], ['a.cpp', '--bogus'], ['--prune', '--bogus'],
                     ['--prune', '--paths', 'a/', '--bogus'], ['--record', 'a.cpp']):
            status, calls, out = self.size(*argv)
            self.assertEqual((status, calls), (2, []), argv)
            self.assertIn('[FAIL] unexpected argument', out)

    def test_known_modes_still_run(self):
        for argv, calls in ((['a.cpp'], ['run']), (['--all'], ['tracked_files', 'run']),
                            (['--checks', 'size', 'a.cpp'], ['run']), (['--prune'], ['prune']),
                            (['--record', 'a.cpp'], ['record_files']),
                            (['--record', '--checks', 'size'], ['record']),
                            (['--coverage', 'tcp'],
                             ['tracked_files', 'coverage', 'print_coverage'])):
            self.assertEqual(self.lint(*argv)[1], calls, argv)
        for argv, calls in ((['a.cpp'], ['tracked_sources', 'check']),
                            ([], ['tracked_sources', 'check', 'missing']),
                            (['--prune'], ['prune']), (['--record'], ['record']),
                            (['--self-test'], ['self_test'])):
            self.assertEqual(self.size(*argv)[1], calls, argv)


class Whole(unittest.TestCase):
    def test_an_entry_for_a_file_that_is_gone_fails(self):
        ratchet = {'history': {'gone.cpp': ['comment: CA-4'], SOURCE: ['comment: CA-3']}}
        got = sl.gone([SOURCE], ratchet, ('history',))
        self.assertEqual([(p, c) for p, _, c, _ in got], [('gone.cpp', 'history')])

    def test_prune_drops_fixed_items_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / 'libraries').mkdir()
            (root / 'libraries/a.cpp').write_text('// CA-4 and CA-5\n')
            path = root / 'ratchet.json'
            path.write_text(json.dumps({'history': {
                'libraries/a.cpp': ['comment: CA-3', 'comment: CA-4'],
                'libraries/gone.cpp': ['comment: CA-1']}}))
            with redirect_stdout(io.StringIO()):
                sl.prune(str(root), str(path), ['libraries/a.cpp'])
            self.assertEqual(json.loads(path.read_text())['history'],
                             {'libraries/a.cpp': ['comment: CA-4']})

    def test_record_refuses_a_check_with_entries(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / 'ratchet.json'
            path.write_text(json.dumps({'history': {'a.cpp': ['comment: CA-4']}}))
            with redirect_stdout(io.StringIO()):
                self.assertEqual(sl.record(('history',), tmp, str(path)), 1)
            self.assertEqual(json.loads(path.read_text()),
                             {'history': {'a.cpp': ['comment: CA-4']}})

    def test_record_files_sets_each_files_backlog_to_its_findings(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / 'libraries').mkdir()
            # Two findings of one item: both go back (a set would keep one).
            (root / 'libraries/a.cpp').write_text('// CA-4 and CA-4, CA-5\n')
            (root / 'libraries/clean.cpp').write_text('// clean\n')
            path = root / 'ratchet.json'
            path.write_text(json.dumps({'history': {
                'libraries/a.cpp': ['comment: CA-4'], 'libraries/clean.cpp': ['comment: CA-1'],
                'libraries/other.cpp': ['comment: CA-9']}}))
            lines = []
            self.assertEqual(sl.record_files(['libraries/a.cpp', 'libraries/clean.cpp'],
                                             ('history',), str(root), str(path),
                                             out=lines.append), 0)
            self.assertEqual(json.loads(path.read_text())['history'], {
                'libraries/a.cpp': ['comment: CA-4', 'comment: CA-4', 'comment: CA-5'],
                'libraries/other.cpp': ['comment: CA-9']})
            self.assertEqual(lines, [
                '+ history libraries/a.cpp: comment: CA-4',
                '+ history libraries/a.cpp: comment: CA-5',
                '- history libraries/clean.cpp: comment: CA-1',
                'ratchet: +2 -1 items, 0 counts changed, in 2 files'])

    def test_record_files_holds_a_header_bodies_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / HEADER).parent.mkdir(parents=True)
            text = PREAMBLE + 'int f(int x) {\n%s\n  return x;\n}\n' % body(420)
            (root / HEADER).write_text(text)
            path = root / 'ratchet.json'
            path.write_text('{}')
            with redirect_stdout(io.StringIO()):
                sl.record_files([HEADER], ('header-bodies', 'size'), str(root), str(path))
            nonblank = sum(1 for line in text.split('\n') if line.strip())
            self.assertEqual(json.loads(path.read_text()),
                             {'header-bodies': {HEADER: nonblank}})
            (root / HEADER).write_text(PREAMBLE)
            with redirect_stdout(io.StringIO()):
                sl.record_files([HEADER], ('header-bodies',), str(root), str(path))
            self.assertEqual(json.loads(path.read_text()), {'header-bodies': {}})

    def test_record_with_files_records_them(self):
        from unittest.mock import patch
        with patch.object(sl, 'record_files', return_value=0) as files, \
                patch.object(sl, 'record', return_value=0) as whole:
            sl.main(['--record', 'a.cpp', 'b.cpp', '--checks', 'history'])
            files.assert_called_once_with(['a.cpp', 'b.cpp'], ('history',))
            whole.assert_not_called()
            sl.main(['--record', '--checks', 'history'])
            whole.assert_called_once_with(('history',))

    def test_the_report_gives_one_remedy_per_check_with_an_example(self):
        lines = []
        sl.report([('a.cpp', 3, 'history', 'cites CA-4'), ('b.cpp', 5, 'history', 'cites x')],
                  out=lines.append)
        self.assertEqual(lines[:2], ['    a.cpp:3: [history] cites CA-4',
                                     '    b.cpp:5: [history] cites x'])
        self.assertEqual(len(lines), 3)
        self.assertIn('Example:', lines[2])

    def test_every_check_has_a_remedy_with_an_example(self):
        for check in sl.CHECKS:
            self.assertIn('xample', sl.REMEDY[check], check)


if __name__ == '__main__':
    unittest.main()
