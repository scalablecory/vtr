"""tools/check-release: the README and convention scans (review AW B2, B5, B18) and the
ratchet that holds their backlog."""
import contextlib
import datetime
import io
import json
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'check-release'))
import check_release  # noqa: E402
import probe_checks  # noqa: E402
import readme_checks as rc  # noqa: E402


def make(root, files):
    """Writes {relative path: text} under root; returns root as a Path."""
    root = pathlib.Path(root)
    for rel, text in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
    return root


def tree(words=(), tests=(), files=(), presets=()):
    t = rc.Tree.__new__(rc.Tree)
    t.words, t.tests, t.files, t.presets = set(words), set(tests), list(files), set(presets)
    t.sources = {}
    t.probed = probe_checks.Probed('/nonexistent', files, ())
    t.top = {f.split('/')[0] for f in files} | {'libraries'}
    return t


HEADERS = {'include/vtr/x/a.hpp': '', 'include/vtr/x/b.hpp': '', 'include/vtr/x/detail/c.hpp': '',
           'src/d.cpp': ''}


class Files(unittest.TestCase):
    def test_every_file_named_in_any_of_three_forms(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, HEADERS)
            text = ('## Files\n- `include/vtr/x/a.hpp`: a\n- `vtr/x/b.hpp`: b\n'
                    '- `detail/c.hpp`: c\n- `src/d.cpp`: d\n')
            self.assertEqual(rc.files_findings(d, text), [])

    def test_an_unnamed_file_is_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, HEADERS)
            text = '## Files\n- `vtr/x/a.hpp`\n- `vtr/x/b.hpp`\n- `detail/c.hpp`\n'
            self.assertEqual(rc.files_findings(d, text), [('files', 'does not name src/d.cpp')])

    def test_a_named_file_that_does_not_exist_is_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'include/vtr/x/a.hpp': ''})
            text = '## Files\n- `vtr/x/a.hpp`\n- `src/gone.cpp`: removed\n'
            self.assertEqual(rc.files_findings(d, text),
                             [('files', 'names src/gone.cpp, which does not exist')])

    def test_a_section_is_required_above_the_threshold_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, HEADERS)
            self.assertEqual(rc.files_findings(d, '# x\n'), [('files', 'no Files section')])
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'include/vtr/x/a.hpp': ''})
            self.assertEqual(rc.files_findings(d, '# x\n'), [])


class NamesLine(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = make(self.tmp.name, {'include/vtr/x/a.hpp': 'namespace vtr::x {}\n'})
        self.comp = {'name': 'x-lib', 'dir': str(self.d)}

    def tearDown(self):
        self.tmp.cleanup()

    def test_a_true_line_passes_even_across_a_line_break(self):
        text = 'Names: target `vtr::x-lib`, include `<vtr/x/...>`, namespace\n`vtr::x`.\n'
        self.assertEqual(rc.names_line_findings(self.comp, self.d, text), [])

    def test_a_missing_line(self):
        self.assertEqual(rc.names_line_findings(self.comp, self.d, '# x\n'),
                         [('names-line', 'no Names: line')])

    def test_each_wrong_field(self):
        text = 'Names: target `vtr::y`, include `<vtr/y/...>`, namespace `vtr::y`.\n'
        got = [item.split(' ')[0] for _, item in rc.names_line_findings(self.comp, self.d, text)]
        self.assertEqual(got, ['target', 'include', 'namespace'])

    def test_a_board_platform_names_its_images(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'CMakeLists.txt': 'vtr_kernel_image(NAME app_b SOURCES x.cpp)\n'})
            comp = {'name': 'b', 'dir': str(d), 'kind': 'platform'}
            self.assertEqual(rc.names_line_findings(comp, d, 'Names: images `app_b`.\n'), [])
            self.assertEqual(rc.names_line_findings(comp, d, 'Names: images `app_c`.\n'),
                             [('names-line', 'image app_c is not defined in CMakeLists.txt')])
            self.assertEqual(rc.names_line_findings(comp, d, 'Names: target `vtr::b`.\n'),
                             [('names-line', 'a platform without include/ names its images')])


class HeaderSet(unittest.TestCase):
    """A header set (cmake/registry.json's header_sets): no target, an include directory per
    host part, and a README with the sections and declaration lines but no version."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = make(self.tmp.name, {'linux/include/vtr/h/a.hpp': 'namespace vtr::h {}\n',
                                      'uefi/include/vtr/w/b.hpp': 'namespace vtr::w {}\n'})
        self.comp = {'name': 'h-set', 'dir': str(self.d), 'kind': 'header-set'}

    def tearDown(self):
        self.tmp.cleanup()

    def test_its_names_line_has_an_include_under_a_part_and_a_namespace_opened(self):
        ok = 'Names: include `<vtr/w/...>`, namespace `vtr::h`.\n'
        self.assertEqual(rc.names_line_findings(self.comp, self.d, ok), [])
        got = rc.names_line_findings(self.comp, self.d,
                                     'Names: include `<vtr/x/...>`, namespace `vtr::x`.\n')
        self.assertEqual([item.split(' ')[0] for _, item in got], ['include', 'namespace'])

    def readme(self, text):
        (self.d / 'README.md').write_text(text)
        return check_release.check(self.comp, {'gate_a'})

    def test_its_release_fields_are_the_readme_alone(self):
        whole = ('Untrusted input: none (why).\nFootprint gate: `gate_a`.\n'
                 '## Ownership, cancellation, allocation\n## Not supported\n## Verification\n')
        self.assertEqual(self.readme(whole), [])  # no CMakeLists.txt, version or CHANGELOG
        self.assertEqual(self.readme('# h\n'), [
            'README section ownership', 'README section Not supported',
            'README section Verification', 'README "Untrusted input:" line',
            'README "Footprint gate:" line'])
        self.assertEqual(self.readme(whole.replace('gate_a', 'gate_b')),
                         ['footprint gate gate_b (not a registered test)'])
        self.assertEqual(self.readme(whole.replace('`gate_a`', 'none')),
                         ['footprint gate (none named) (not a registered test)'])
        (self.d / 'README.md').unlink()
        self.assertEqual(check_release.check(self.comp, set()), ['README.md'])

    def test_the_registry_header_sets_are_components(self):
        names = {c['name']: c['kind'] for c in check_release.components([])}
        self.assertEqual(names.get('web-host'), 'header-set')


class FootprintGate(unittest.TestCase):
    """The README's "Footprint gate:" line of a component with a CMakeLists.txt."""

    def gate_findings(self, where, line):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {where + '/CMakeLists.txt': 'project(x VERSION 0.1.0)\n',
                           where + '/README.md': 'Footprint gate: %s\n' % line}) / where
            found = check_release.check({'name': 'x', 'dir': str(d), 'kind': 'hosted'}, {'gate_a'})
            return [f for f in found if 'ootprint' in f]

    def test_only_a_windows_component_may_have_none_and_says_why(self):
        unnamed = ['README "Footprint gate:" names no test in backticks']
        self.assertEqual(self.gate_findings('hal/windows/x', 'none (no symbol table)'), [])
        self.assertEqual(self.gate_findings('hal/windows/x', 'none'), unnamed)
        self.assertEqual(self.gate_findings('hal/linux/x', 'none (no symbol table)'), unnamed)

    def test_a_named_gate_is_a_registered_test_there_too(self):
        self.assertEqual(self.gate_findings('hal/windows/x', '`gate_a`'), [])
        self.assertEqual(self.gate_findings('hal/windows/x', '`gate_b`'),
                         ['footprint gate gate_b (not a registered test)'])


class HazardsInTheChangelog(unittest.TestCase):
    README = ('## Known hazards\n\n- **A `run` that waits\n  for all.** Text.\n'
              '- **Two at once:** x\n\n## Verification\n\n- **No hazard.** y\n')

    def unnamed(self, log, version='0.1.0', level='experimental'):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'CMakeLists.txt': 'project(x VERSION %s)\n' % version,
                           'CHANGELOG.md': log,
                           'README.md': 'Status: %s (%s).\n' % (level, version) + self.README})
            found = check_release.check({'name': 'x', 'dir': str(d), 'kind': 'hosted'}, set())
        return [line for line in found if 'hazard' in line]

    def test_a_list_of_them_names_each_title_of_the_readme(self):
        one = 'CHANGELOG.md lists hazards, and not the README\'s "Two at once"'
        start = '## Unreleased\n\n- Known hazards (README): a run that\n  waits for all'
        old = '\n\n## 0.1.0\n\n- First.\n'
        self.assertEqual(self.unnamed(start + '.' + old), [one])
        self.assertEqual(self.unnamed(start + '; two at a time.' + old), [one])
        self.assertEqual(self.unnamed(start + '; "Two\n  at once."' + old), [])
        # One named at an earlier version, or in a sentence of its own, is named.
        self.assertEqual(self.unnamed(start + '.' + old + '- "Two at once" is a hazard.\n'), [])

    def test_a_changelog_without_a_list_may_leave_them_out(self):
        self.assertEqual(self.unnamed('## 0.1.0\n\n- A known hazard is gone: "Three".\n'), [])

    def test_the_notes_of_a_release_name_all_also_one_over_two_lines(self):
        log = '## 0.4.0\n\n- Two at once.\n\n## 0.1.0\n\n- A run that waits for all.\n'
        self.assertEqual(self.unnamed(log, '0.4.0', 'preview'), [
            'release notes for 0.4.0 do not name the hazard "A run that waits for all"'])
        self.assertEqual(self.unnamed(
            '## Unreleased\n\n- A run that waits for all.\n\n' + log, '0.4.0', 'preview'), [])


class Identifiers(unittest.TestCase):
    def find(self, text, **kw):
        with tempfile.TemporaryDirectory() as tmp:
            return [i for _, i in rc.unresolved_names(pathlib.Path(tmp), text, tree(**kw))]

    def test_names_that_resolve(self):
        text = ('`ns::run()`, `load_be16`, `x_test`, `x_fuzz`, `shard_test`, `linux-gcc`, '
                '`libraries/a/b.hpp`, `co_yield`, `write`, `GRND_RANDOM`, `currentUtc`')
        self.assertEqual(self.find(text, words={'run', 'load_be16'},
                                   tests={'x_test', 'x_fuzz_replay', 'shard_test_1'},
                                   files=['libraries/a/b.hpp'], presets={'linux-gcc'}), [])

    def test_names_that_do_not(self):
        text = '`ns::gone()`, `gone_too`, `libraries/a/gone.hpp`, `old()`'
        self.assertEqual(self.find(text, files=['libraries/a/b.hpp']),
                         ['ns::gone()', 'gone_too', 'libraries/a/gone.hpp', 'old()'])

    def test_code_blocks_are_not_read(self):
        self.assertEqual(self.find('```\n`gone_name`\n```\n'), [])


class Matrices(unittest.TestCase):
    def test_scope_names_components_three_ways(self):
        with tempfile.TemporaryDirectory() as tmp:
            m = make(tmp, {
                'm/rfc1.md': 'Scope: `tcp::connection` and its use in `netstack`.\n\n| a |\n',
                'm/rfc2.md': 'Scope: the codec in `libraries/net/dhcp`.\n\n',
                'tcp/include/vtr/tcp/t.hpp': 'namespace vtr::tcp {}\n',
                'netstack/x': '', 'dhcp/x': ''})
            root = rc.ROOT
            comps = [{'name': 'tcp', 'dir': str(m / 'tcp')},
                     {'name': 'netstack', 'dir': str(m / 'netstack')},
                     {'name': 'dhcp', 'dir': str(root / 'libraries/net/dhcp')}]
            self.assertEqual(rc.matrix_scopes(comps, m / 'm'),
                             {'tcp': ['rfc1'], 'netstack': ['rfc1'], 'dhcp': ['rfc2']})

    def test_a_shared_namespace_is_its_owners(self):
        with tempfile.TemporaryDirectory() as tmp:
            header = 'namespace vtr::net {}\n'
            m = make(tmp, {'m/rfc1.md': 'Scope: `net::dhcp_host_adapter`.\n\n| a |\n',
                           'neighbors/include/vtr/neighbors/n.hpp': header,
                           'netstack/include/vtr/net/s.hpp': header})
            comps = [{'name': n, 'dir': str(m / n)} for n in ('neighbors', 'netstack')]
            self.assertEqual(rc.registry.SHARED['neighbors'], 'netstack')
            self.assertEqual(rc.matrix_scopes(comps, m / 'm'), {'netstack': ['rfc1']})

    def test_a_readme_must_name_its_matrices(self):
        comp = {'name': 'tcp'}
        scopes = {'tcp': ['rfc9293', 'rfc793']}
        self.assertEqual(rc.matrix_findings(comp, 'see `rfc9293.md`', scopes),
                         [('matrices', 'does not link rfc793.md')])


class Headings(unittest.TestCase):
    def test_the_fixed_set_in_order(self):
        text = ('## Files\n## Ownership, interrupts, allocation\n## Limits and frames\n'
                '## Known hazards\n## Not supported\n## Verification\n## Benchmarks\n')
        self.assertEqual(rc.heading_findings(text), [])

    def test_a_topic_heading_and_one_out_of_order(self):
        text = '## Files\n## SYN cookies\n## Not supported\n## Known hazards\n'
        self.assertEqual(rc.heading_findings(text),
                         [('headings', 'SYN cookies'),
                          ('headings', 'Known hazards after Not supported')])


class TestFiles(unittest.TestCase):
    def test_named_for_the_component(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'tests/serial_bus_test.cpp': '', 'tests/serial_bus2_x.cpp': '',
                           'tests/serial_bus.cpp': '', 'tests/test.cpp': '',
                           'tests/serial_busy_test.cpp': '', 'tests/helper.hpp': ''})
            self.assertEqual(rc.test_file_findings({'name': 'serial-bus'}, d),
                             [('test-files', 'tests/serial_busy_test.cpp'),
                              ('test-files', 'tests/test.cpp')])


class CaseCounts(unittest.TestCase):
    """case-counts: a README's "(N cases)" against the TEST_CASEs of the test's sources (a
    stale `web_fetch_test` count once went unnoticed)."""

    CASES = 'TEST_CASE("a") {}\nTEST_CASE("b" "c") {}\n  TEST_CASE("d") {}\n'

    def test_stated_counts_of_items_and_adjacent_names(self):
        text = ('- `web_test`: matching, `binds_state`,\n  more text (26 cases).\n'
                '- `two_test`: x (3 cases), y (4 cases)\n'
                '- plain item (5 cases)\n'
                '\n`tests/x_test.cpp` (17 cases): prose.\n'
                '```\n- `fenced_test` (9 cases)\n```\n')
        self.assertEqual(rc.stated_counts(text), [('web_test', 26), ('tests/x_test.cpp', 17)])

    def test_nested_items_at_one_indent_are_separate(self):
        text = '- tests:\n  - `a_test`: x (2 cases)\n  - `b_test`: y (3 cases)\n'
        self.assertEqual(rc.stated_counts(text), [('a_test', 2), ('b_test', 3)])

    def test_an_items_count_is_its_leading_tests_not_the_name_before_it(self):
        self.assertEqual(rc.stated_counts('- `a_test`: `b_test` (2 cases).\n'), [('a_test', 2)])

    def test_an_item_ends_at_a_blank_line_or_the_next_item(self):
        text = '- `a_test`: x\n\nlater (2 cases)\n- `b_test`: y\n- z (3 cases)\n'
        self.assertEqual(rc.stated_counts(text), [])
        # A line of spaces is blank too.
        self.assertEqual(rc.stated_counts('- `a_test`: x\n   \n  later (2 cases)\n'), [])
        # An unindented line ends it, and a nested item is not its text.
        self.assertEqual(rc.stated_counts('- `a_test`: x\nlater (2 cases)\n'), [])
        self.assertEqual(rc.stated_counts('- `a_test`: x\n  - a sub-item (3 cases)\n'), [])

    def test_counts_against_the_sources_and_a_named_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'tests/a.cpp': self.CASES, 'tests/b.cpp': 'TEST_CASE("e") {}\n',
                           'README.md': '- `ab_test`: all (4 cases).\n- `c_test` (1 case)\n'
                                        '- `unknown_test` (8 cases)\n',
                           'tests/README.md': '`tests/a.cpp` (2 cases): stale.\n'})
            sources = {'ab_test': [str(d / 'tests/a.cpp'), str(d / 'tests/b.cpp')],
                       'c_test': [str(d / 'tests/b.cpp')]}
            self.assertEqual(rc.case_count_findings(d, sources), [
                ('case-counts', 'tests/README.md: `tests/a.cpp` states 2, its sources hold 3')])

    def test_a_stale_count_in_the_readme_is_found(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'tests/a.cpp': self.CASES, 'README.md': '- `a_test`: x (11 cases).\n'})
            self.assertEqual(rc.case_count_findings(d, {'a_test': [str(d / 'tests/a.cpp')]}),
                             [('case-counts', 'README.md: `a_test` states 11, its sources hold 3')])

    def test_findings_include_case_counts(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'tests/a.cpp': self.CASES, 'README.md': '- `a_test`: x (1 case).\n'})
            t = tree()
            t.sources = {'a_test': [str(d / 'tests/a.cpp')]}
            found = rc.findings({'name': 'a', 'dir': str(d), 'kind': 'portable'}, t, {})
            self.assertIn(('case-counts', 'README.md: `a_test` states 1, its sources hold 3'),
                          found)


class ConfigValid(unittest.TestCase):
    def test_member_free_and_missing(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = make(tmp, {'include/vtr/x/a.hpp': (
                'struct a_config {\n  int n;\n  bool valid() const noexcept;\n};\n'
                'struct b_config {\n  struct inner { int m; };\n};\n'
                'bool valid(const b_config& c) noexcept;\n'
                'struct c_config {\n  int n;\n};\n'
                'struct d_config;\n'
                'struct e_config {\n  static constexpr int n = 1;\n};\n'
                'template <std::derived_from<e_config> C>\n'
                'constexpr bool valid(const C&) noexcept;\n'
                'struct f_config {\n  static constexpr int n = 1;\n};\n'
                'template <std::derived_from<f_config> C>\n'
                'constexpr bool valid(const int&) noexcept;\n')})
            self.assertEqual(rc.config_findings(d), [('config-valid', 'vtr/x/a.hpp c_config'),
                                                     ('config-valid', 'vtr/x/a.hpp f_config')])


class Freestanding(unittest.TestCase):
    """The `freestanding` check: which components of headers alone a freestanding build
    compiles."""
    FILES = {
        'CMakeLists.txt': 'add_library(layout OBJECT tests/freestanding/layout.cpp)\n'
                          'add_library(vtr_freestanding_probe OBJECT tests/freestanding/p.cpp\n'
                          '  tests/freestanding/q.cpp)\n'
                          'vtr_image(NAME freestanding_link_probe SOURCES tests/link.cpp DEPS a)\n',
        'tests/freestanding/layout.cpp': '#include <vtr/lone/lone.hpp>\n',
        'tests/freestanding/p.cpp': '#include <vtr/direct/direct.hpp>\n',
        'tests/freestanding/q.cpp': '',
        'tests/link.cpp': '#  include "vtr/linked/linked.hpp"\n',
        'libraries/core/direct/include/vtr/direct/direct.hpp': '#include <vtr/below/below.hpp>\n',
        'libraries/core/built/src/built.cpp': '#include <vtr/of_source/of_source.hpp>\n',
        'libraries/core/built/include/vtr/built/built.hpp': '',
        'hal/board-user/include/vtr/board_user/user.hpp': '',
        'hal/board-user/examples/b.cpp': '#include <vtr/board_user/user.hpp>\n',
        'libraries/core/lone/examples/run.cpp': '#include <vtr/lone/lone.hpp>\n',
    }

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        files = dict(self.FILES)
        for name in ('linked', 'below', 'of_source', 'lone', 'unlisted'):
            files['libraries/core/%s/include/vtr/%s/%s.hpp' % ((name,) * 3)] = ''
        for name in ('direct', 'built', 'linked', 'below', 'of_source', 'lone', 'unlisted'):
            files.setdefault('libraries/core/%s/CMakeLists.txt' % name, '')
        files['libraries/core/lone/CMakeLists.txt'] = \
            'vtr_example(NAME r SOURCES examples/run.cpp)\n'
        files['hal/board-user/CMakeLists.txt'] = \
            'vtr_example(NAME b SOURCES examples/b.cpp DEPS x BOARD arm)\n'
        self.root, self.files = make(tmp.name, files), list(files)

    def found(self):
        probed = probe_checks.Probed(self.root, self.files, (
            'direct', 'built', 'linked', 'below', 'of_source', 'lone', 'board-user'))
        return [n for n in [*probed.dirs, 'unlisted'] if probed.findings(n)]

    def test_only_what_no_freestanding_build_includes_is_found(self):
        # `lone` is in another target of the root file and in a hosted example.
        self.assertEqual(self.found(), ['lone'])
        make(self.root, {'tests/freestanding/q.cpp': '#include <vtr/lone/lone.hpp>\n'})
        self.assertEqual(self.found(), [])

    def test_no_probe_in_the_root_file_finds_what_only_that_reached(self):
        make(self.root, {'CMakeLists.txt': ''})
        self.assertEqual(self.found(), ['direct', 'linked', 'below', 'lone'])

    def test_it_is_among_the_findings_of_a_component(self):
        t = tree()
        t.probed = probe_checks.Probed(self.root, self.files, ('lone',))
        comp = {'name': 'lone', 'dir': str(self.root / 'libraries/core/lone'),
                'kind': 'portable'}
        self.assertIn(('freestanding', probe_checks.UNPROBED), rc.findings(comp, t, {}))


class Ratchet(unittest.TestCase):
    TODAY = datetime.date(2026, 12, 13)

    def test_held_new_fixed_and_expired(self):
        ratchet = {'headings': {'held': {'c': ['API', 'Old']}},
                   'files': {'until': '2026-12-01', 'held': {'c': ['no Files section']}}}
        found = [('headings', 'API'), ('headings', 'New'), ('files', 'no Files section')]
        fails, held = check_release.hold('c', found, ratchet, self.TODAY)
        self.assertEqual(held, 1)
        self.assertEqual(fails, ['headings: New',
                                 'files: no Files section (the ratchet ended 2026-12-01)',
                                 'headings: "Old" is fixed; remove it from ratchet.json'])

    def test_known_names_and_skipped_checks(self):
        ratchet = {'known': {'c': {'gen_name': 'generated', 'now_real': 'generated'}},
                   'identifiers': {'held': {'c': ['stale']}}}
        fails, held = check_release.hold('c', [('identifiers', 'gen_name')], ratchet,
                                         self.TODAY)
        self.assertEqual(fails, ['identifiers: "stale" is fixed; remove it from ratchet.json',
                                 'identifiers: "now_real" now resolves; remove it from known'])
        self.assertEqual(check_release.hold('c', [], ratchet, self.TODAY,
                                            skip=('identifiers',)), ([], 0))


class Exemplars(unittest.TestCase):
    ROOT = check_release.ROOT
    COMPS = [{'name': 'ti', 'dir': str(ROOT / 'hal/ti')},
             {'name': 'phy', 'dir': str(ROOT / 'libraries/net/phy')},
             {'name': 'rpi-3b', 'dir': str(ROOT / 'platforms/rpi-3b')}]
    TABLE = ('| Kind | Exemplar | Copy |\n|---|---|---|\n'
             '| Driver | `hal/ti` | `libraries/net/http` in the third column is not read |\n'
             '| Board | `platforms/rpi-3b` with `examples/web-app/rpi_app.hpp` | x |\n'
             '| README | `libraries/net/phy/README.md` | y |\n')

    def test_an_exemplar_with_a_held_finding_fails(self):
        ratchet = {'_doc': [], 'known': {'ti': {'x': 'why'}},
                   'headings': {'held': {'ti': ['API'], 'http': ['Old']}},
                   'names-line': {'held': {'phy': ['no Names: line']}}}
        self.assertEqual(check_release.exemplar_findings(self.TABLE, self.COMPS, ratchet),
                         ['ti holds 1 headings finding(s) in ratchet.json (API)',
                          'phy holds 1 names-line finding(s) in ratchet.json (no Names: line)'])

    def test_conforming_exemplars_pass(self):
        ratchet = {'headings': {'held': {'http': ['Old']}}}
        self.assertEqual(check_release.exemplar_findings(self.TABLE, self.COMPS, ratchet), [])

    def test_a_path_that_names_no_component_or_an_empty_table_fails(self):
        table = '| K | E |\n|---|---|\n| x | `libraries/net/nowhere` |\n'
        self.assertEqual(check_release.exemplar_findings(table, self.COMPS, {}),
                         ['libraries/net/nowhere names no component'])
        self.assertEqual(check_release.exemplar_findings('no table', self.COMPS, {}),
                         ['no exemplar found in the table'])

    def test_the_skill_names_only_conforming_exemplars(self):
        comps = [{'name': n, 'dir': str(self.ROOT / d)} for n, d in (
            ('ti', 'hal/ti'), ('ntp', 'libraries/net/ntp'), ('http', 'libraries/net/http'),
            ('http2', 'libraries/net/http2'), ('servo', 'libraries/time/servo'),
            ('rpi-3b', 'platforms/rpi-3b'), ('phy', 'libraries/net/phy'))]
        self.assertEqual(check_release.exemplar_findings(
            check_release.EXEMPLARS.read_text(), comps,
            json.loads(check_release.RATCHET.read_text())), [])


class OfACommit(unittest.TestCase):
    """--of FILE...: the components of the public headers that a commit changes."""

    @staticmethod
    def component_of(path):
        parts = path.split('/')
        return None if 'gone' in parts else (parts[2], '/'.join(parts[:3]))

    def test_only_the_components_of_public_headers(self):
        self.assertEqual(check_release.with_public_headers([
            'libraries/core/b/include/vtr/b/x.hpp', 'libraries/core/b/include/vtr/b/y.h',
            'libraries/core/a/include/vtr/a.hpp', 'libraries/core/c/src/c.hpp',
            'libraries/core/d/include/vtr/d.md', 'libraries/core/gone/include/vtr/g.hpp',
            'examples/demos/e/include/e.hpp'], self.component_of), ['a', 'b'])

    def run_it(self, *files):
        import gate
        with mock.patch.object(sys, 'argv', ['check_release.py', 'no/linux-gcc', '--of', *files]), \
                mock.patch.object(gate, 'component_of', lambda f, root: self.component_of(f)), \
                contextlib.redirect_stdout(io.StringIO()) as said:
            check_release.main()
        return said.getvalue()

    def test_without_a_configured_tree_it_says_what_was_not_checked(self):
        self.assertEqual(self.run_it('libraries/core/b/include/b.hpp',
                                     'libraries/core/a/include/a.hpp'),
                         '[note] not checked, since no/linux-gcc is not configured: '
                         'tools/check.py gate a,b --only release\n')

    def test_no_component_is_not_every_component(self):
        self.assertIn('no component has one', self.run_it('libraries/core/gone/include/g.hpp'))


class RatchetFile(unittest.TestCase):
    def test_known_names_do_not_resolve_through_the_ratchet_itself(self):
        known = json.loads(check_release.RATCHET.read_text())['known']
        words = rc.Tree(set(), set()).words
        self.assertEqual([n for names in known.values() for n in names if n in words], [])


class Chosen(unittest.TestCase):
    """Which components a run checks: --only finds one that another preset alone has, and a
    run that checks nothing fails or says why."""
    LIB = {'name': 'lib', 'dir': '/r/libraries/a/lib', 'kind': 'portable'}
    TOOL = {'name': 'harness', 'dir': '/r/libraries/a/harness', 'kind': 'tool'}
    WIN = {'name': 'win', 'dir': '/r/hal/windows/win', 'kind': 'hosted'}

    def run_main(self, *only):
        """(exit status, output, the components checked)."""
        presets = check_release.Presets()
        presets.components = {c['name']: c for c in (self.LIB, self.TOOL, self.WIN)}
        checked, out = [], io.StringIO()
        with tempfile.TemporaryDirectory() as tmp, contextlib.ExitStack() as stack:
            root = make(tmp, {'b/vtr-manifest.json': json.dumps([self.LIB, self.TOOL]),
                              'platforms/x': ''})
            argv = ['x', str(root / 'b')] + (['--only', *only] if only else [])
            for one in (
                    mock.patch.object(sys, 'argv', argv),
                    mock.patch.object(check_release, 'ROOT', root),
                    mock.patch.object(check_release.registry, 'header_sets', return_value=()),
                    mock.patch.object(check_release, 'read_presets', return_value=presets),
                    mock.patch.object(check_release, 'cmake_tests_presets', return_value=set()),
                    mock.patch.object(check_release, 'usage_findings', return_value=[]),
                    mock.patch.object(check_release, 'exemplar_findings', return_value=[]),
                    mock.patch.object(check_release.usage_current, 'Branch'),
                    mock.patch.object(rc, 'Tree'),
                    mock.patch.object(rc, 'findings', return_value=[]),
                    mock.patch.object(rc, 'matrix_scopes', side_effect=self.scoped),
                    mock.patch.object(check_release, 'check', side_effect=lambda comp, tests:
                                      checked.append(comp['name']) or [])):
                stack.enter_context(one)
            with contextlib.redirect_stdout(out), self.assertRaises(SystemExit) as end:
                check_release.main()
        return end.exception.code, out.getvalue(), checked

    def scoped(self, comps):
        self.scopes = [c['name'] for c in comps]
        return {}

    def test_a_component_in_place_of_the_build_directory_is_refused_with_the_command(self):
        for given, advice in (('lib', 'For the component: tools/check.py precheck lib\n'),
                              ('build/none', 'It is build/PRESET, after cmake --preset PRESET\n')):
            with mock.patch.object(sys, 'argv', ['x', given]), \
                    contextlib.redirect_stderr(io.StringIO()) as err, \
                    self.assertRaises(SystemExit) as end:
                check_release.main()
            self.assertEqual(end.exception.code, 2)
            self.assertTrue(err.getvalue().endswith(
                '%s is no configured build directory. %s' % (given, advice)), err.getvalue())

    def test_a_component_of_another_preset_is_checked_by_name(self):
        status, out, checked = self.run_main('win')
        self.assertEqual((status, checked), (0, ['win']))
        self.assertIn('check_release: 1 checked, 0 failed', out)
        self.assertEqual(self.scopes, ['lib', 'win'])

    def test_a_name_that_no_preset_has_fails(self):
        status, out, checked = self.run_main('lib', 'nobody')
        self.assertEqual((status, checked), (1, ['lib']))
        self.assertIn('[FAIL] nobody             no preset has a component of this name', out)
        self.assertIn('1 checked, 1 failed', out)

    def test_a_tool_has_no_release_check_and_a_line_says_so(self):
        status, out, checked = self.run_main('harness')
        self.assertEqual((status, checked), (0, []))
        self.assertIn('[skip] release harness: a component of kind tool has no', out)

    def test_a_whole_run_checks_every_presets_components(self):
        status, out, checked = self.run_main()
        self.assertEqual((status, checked), (0, ['lib', 'win']))
        self.assertIn('check_release: 2 checked, 0 failed', out)
        self.assertEqual(self.scopes, ['lib', 'win'])

    def test_the_guides_are_checked_with_what_was_read_of_the_presets(self):
        for guides, status in ((0, 0), (1, 1)):
            with mock.patch.dict(sys.modules, usage=mock.Mock(check=mock.Mock(
                    return_value=guides))):
                self.assertEqual(self.run_main('win')[0], 0)
                sys.modules['usage'].check.assert_not_called()
                with mock.patch.object(check_release.argparse.ArgumentParser, 'parse_args',
                                       self.with_guides):
                    self.assertEqual(self.run_main('win')[0], status)
                (presets,), _ = sys.modules['usage'].check.call_args
                self.assertEqual(sorted(presets.components), ['harness', 'lib', 'win'])

    @staticmethod
    def with_guides(parser):
        args, _ = parser.parse_known_args([*sys.argv[1:], '--guides'])
        return args

    def test_the_case_counts_of_windows_tests_are_read_too(self):
        def interpret(preset):
            it = check_release.cmake_tests.Interp({})
            here = {'linux-gcc': {'lib_test': ['a'], 'script': None},
                    'windows-clang': {'win_test': ['b'], 'lib_test': ['c']},
                    'linux-fuzz': {'fuzz_test': ['d']}}
            if preset not in here:
                raise check_release.cmake_tests.Unsupported('x')
            for name, sources in here[preset].items():
                it.top['tests'].append(name)
                it.commands[name] = name
                it.words[name], it.sources[name] = [], sources
            return it
        with mock.patch.object(check_release, 'ProcessPoolExecutor', Here), \
                mock.patch.object(check_release.cmake_tests, 'interpret', interpret), \
                mock.patch.object(check_release.cmake_tests, 'ctest_names', return_value=None), \
                mock.patch.object(check_release.cmake_tests, 'manifest_of', return_value=[]):
            self.assertEqual(
                check_release.read_presets(('linux-gcc', 'windows-clang', 'linux-fuzz')).sources,
                {'lib_test': ['a'], 'win_test': ['b']})
            self.assertEqual(check_release.read_presets(('wasm',)).sources, {})


class Here:
    """A ProcessPoolExecutor that works in this process."""

    def __init__(self, max_workers):
        self.map = map

    def __enter__(self):
        return self

    def __exit__(self, *_):
        pass


class TestNames(unittest.TestCase):
    def test_a_preset_that_cannot_be_read_is_reported_not_failed(self):
        presets = check_release.read_presets(('no-such-preset',))
        self.assertEqual(presets.tests, set())
        self.assertIn('no-such-preset', presets.unread)
        self.assertFalse(presets.examples_whole)

    def test_both_compilers_presets_are_read(self):
        # An example may print other numbers under each compiler, one expected output each.
        self.assertLessEqual({'linux-gcc', 'linux-clang'}, set(check_release.PRESETS))

    def test_what_a_tier_runs_of_a_preset_is_among_its_examples(self):
        def read(preset):
            it = check_release.cmake_tests.Interp({})
            it.top['tests'] += ['boot', 'week']
            it.words.update(boot=[], week=[])
            it.labels['week'] = ['long']
            with mock.patch.object(check_release.cmake_tests, 'interpret', return_value=it), \
                    mock.patch.object(check_release.cmake_tests, 'manifest_of', return_value=[]):
                return [t['test'] for t in check_release._preset_tests(preset)[3]]
        self.assertEqual(read('qemu-cortex-m'), ['boot'])
        self.assertEqual(read('windows-clang'), [])


class Usage(unittest.TestCase):
    """usage_findings: what of a usage guide is not current. The parts have their own tests
    (test_usage_guide.py, test_usage_current.py); these show that each is asked."""
    GUIDE = ('# x: counts things\n\nThe problem.\n\n## A first program\n\n'
             '<!-- example: examples/a.cpp -->\n```cpp\nint main() {}\n```\n\n'
             '<!-- output: examples/a.out -->\n```text\nit ran\n```\n\n'
             '## Count more\n\n<!-- example: examples/a.cpp -->\n```cpp\nint main() {}\n```\n\n'
             '## When it goes wrong\n\n## Testing your program\n\n## Where it stands\n\n'
             'Grade: **informed demo**.\n\n' + check_release.usage_guide.NOTE +
             '\n\n- `int main()` breaks 1: why\n')

    def find(self, guide=GUIDE, output=True, whole=True, base=None, branch=()):
        with tempfile.TemporaryDirectory() as tmp:
            root = make(tmp, {'libraries/x/examples/a.cpp': 'int main() {}\n',
                              'libraries/x/examples/a.out': 'it ran\n'})
            d = root / 'libraries/x'
            if guide:
                (d / 'USAGE.md').write_text(guide)
            presets = check_release.Presets()
            presets.examples_whole = whole
            if output:
                presets.examples = [{'test': 'a_runs', 'expected': str(d / 'examples/a.out'),
                                     'files': [str(d / 'examples/a.cpp')]}]
            asked = []
            stub = mock.Mock(root=root, base=base)
            stub.problems = lambda rel: asked.append(rel) or list(branch)
            got = check_release.usage_findings({'name': 'x', 'dir': str(d)}, presets, stub)
            self.assertEqual(asked, ['libraries/x'] if base else [])
            return got

    def test_a_current_guide_and_a_component_without_one_pass(self):
        self.assertEqual(self.find(), [])
        self.assertEqual(self.find(guide='', output=False), [])

    def test_a_guide_without_the_sentence_above_its_frictions_is_a_finding(self):
        note = check_release.usage_guide.NOTE + '\n\n'
        self.assertIn('lacks the sentence', self.find(self.GUIDE.replace(note, ''))[0])

    def test_each_part_of_the_guide_is_checked(self):
        self.assertIn('usage: its first line', self.find(self.GUIDE.replace('# x', '# y'))[0])
        self.assertIn('not the text of', self.find(self.GUIDE.replace('() {}', '() { }'))[0])
        self.assertIn('no example', self.find(output=False)[0])
        self.assertIn('no example has this line', self.find(
            self.GUIDE.replace('- `int main()`', '- `int gone()`'))[0])

    def test_examples_are_not_judged_while_a_preset_is_unread(self):
        self.assertEqual(self.find(output=False, whole=False), [])

    def test_what_the_branch_left_behind_is_a_finding_with_or_without_a_guide(self):
        self.assertEqual(self.find(base='abc', branch=['headers']), ['usage: headers'])
        self.assertEqual(self.find(guide='', base='abc', branch=['gone']), ['usage: gone'])

    def test_every_check_is_one_a_readme_edit_or_code_ends(self):
        self.assertLess(set(rc.CODE_ONLY), set(rc.REMEDY))
        ratchet = json.loads(check_release.RATCHET.read_text())
        self.assertLessEqual(set(ratchet) - {'_doc', 'known'}, set(rc.REMEDY))


if __name__ == '__main__':
    unittest.main()
