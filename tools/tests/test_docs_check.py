"""tools/check-deps/docs_check.py: component rows, links and anchors, ticks over gaps
(phase 13h B1, B6, B7). Mutations: tools/tests/docs_check_mutations.json."""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'check-deps'))
import docs_check


def tree(files):
    """A temporary tree holding {relative path: text}; directories end in '/'."""
    d = tempfile.TemporaryDirectory()
    for rel, text in files.items():
        p = os.path.join(d.name, rel)
        if rel.endswith('/'):
            os.makedirs(p, exist_ok=True)
            continue
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'w') as f:
            f.write(text)
    return d


LIBRARIES = '| Area | Libraries |\n|---|---|\n| `net/` | tcp, udp (datagrams, ports); dns |\n'
HAL = ('| Backend | Components |\n|---|---|\n| `linux/` | `uring` (io_uring), `random-linux` |\n'
       '| `virtio/` | the driver |\n')
PLATFORMS = '| Platform |\n|---|\n| [`x86_64-uefi`](x86_64-uefi/README.md): M1 |\n'
EXAMPLES = '- [`web-app`](web-app/README.md): the M1 application.\n'


def good_tree(**extra):
    files = {'libraries/README.md': LIBRARIES, 'libraries/net/tcp/': '',
             'libraries/net/udp/': '', 'libraries/net/dns/': '',
             'hal/README.md': HAL, 'hal/virtio/CMakeLists.txt': '',
             'hal/linux/uring/': '', 'hal/linux/random-linux/': '',
             'platforms/README.md': PLATFORMS, 'platforms/x86_64-uefi/': '',
             'examples/README.md': EXAMPLES, 'examples/web-app/': ''}
    files.update(extra)
    return tree(files)


class Rows(unittest.TestCase):
    def test_every_component_with_a_row_passes(self):
        with good_tree() as root:
            self.assertEqual(docs_check.check_rows(root), [])

    def test_library_missing_from_its_area_row(self):
        with good_tree(**{'libraries/net/dhcp6/': ''}) as root:
            errors = docs_check.check_rows(root)
        self.assertEqual(len(errors), 1)
        self.assertIn('libraries/net/dhcp6: no row in libraries/README.md', errors[0])
        self.assertIn('`net/` row', errors[0])  # the remedy

    def test_word_inside_a_parenthesis_is_not_the_name(self):
        # "ports" appears in udp's parenthesis after a comma: it counts as a listed word,
        # which is harmless; a library named in no piece still fails.
        with good_tree(**{'libraries/net/mdns/': ''}) as root:
            self.assertEqual(len(docs_check.check_rows(root)), 1)

    def test_hal_component_without_a_row(self):
        with good_tree(**{'hal/sdhci/CMakeLists.txt': ''}) as root:
            errors = docs_check.check_rows(root)
        self.assertEqual(len(errors), 1)
        self.assertIn('hal/sdhci: no row in hal/README.md', errors[0])

    def test_hal_backend_component_not_named_in_its_row(self):
        with good_tree(**{'hal/linux/topology-linux/': ''}) as root:
            errors = docs_check.check_rows(root)
        self.assertEqual(len(errors), 1)
        self.assertIn('hal/linux/topology-linux', errors[0])

    def test_platform_and_example_without_a_row(self):
        with good_tree(**{'platforms/rpi-3b/': '', 'examples/https/': ''}) as root:
            errors = docs_check.check_rows(root)
        self.assertEqual(sorted(e.split(':')[0] for e in errors),
                         ['examples/https', 'platforms/rpi-3b'])

    def test_a_name_in_prose_is_not_a_row(self):
        readme = EXAMPLES + '\nThe `https` example is described elsewhere.\n'
        with good_tree(**{'examples/README.md': readme, 'examples/https/': ''}) as root:
            self.assertEqual(len(docs_check.check_rows(root)), 1)


class Slugs(unittest.TestCase):
    def test_github_slug(self):
        self.assertEqual(docs_check.slug('What "implemented" means'), 'what-implemented-means')
        self.assertEqual(docs_check.slug('M2 definition'), 'm2-definition')
        self.assertEqual(docs_check.slug('`ci.sh deps` and [the rules](x.md)'),
                         'cish-deps-and-the-rules')
        self.assertEqual(docs_check.slug('Wave 3: the checks (light builds)'),
                         'wave-3-the-checks-light-builds')

    def test_repeated_heading_and_html_anchor(self):
        text = '# A\n## Notes\n## Notes\n<a id="kept"></a>\n```\n# not a heading\n```\n'
        self.assertEqual(docs_check.anchors(text), {'a', 'notes', 'notes-1', 'kept'})


class Links(unittest.TestCase):
    def check(self, doc, **extra):
        files = {'doc.md': doc, 'other.md': '# Other\n## Part two\n'}
        files.update(extra)
        with tree(files) as root:
            return docs_check.check_links(root, sorted(f for f in files if f.endswith('.md')))

    def test_good_links(self):
        self.assertEqual(self.check('[a](other.md) [b](other.md#part-two) [c](#top)\n# Top\n'
                                    '[web](https://example.com/x.md#y) [d](sub/)',
                                    **{'sub/x': ''}), [])

    def test_missing_file(self):
        errors = self.check('see [gone](gone.md)\n')
        self.assertEqual(len(errors), 1)
        self.assertIn('doc.md:1: link to gone.md, which does not exist', errors[0])

    def test_missing_anchor_in_another_file(self):
        errors = self.check('\n[b](other.md#part-three)\n')
        self.assertEqual(len(errors), 1)
        self.assertIn('doc.md:2: link to other.md#part-three', errors[0])
        self.assertIn('slug of a heading', errors[0])  # the remedy

    def test_missing_anchor_in_the_same_file(self):
        self.assertEqual(len(self.check('[x](#nowhere)\n# Somewhere\n')), 1)

    def test_code_is_not_a_link(self):
        self.assertEqual(self.check('`[x](gone.md)`\n```\n[y](gone.md)\n```\n'), [])


class Paths(unittest.TestCase):
    DOC = ('See `libraries/net/tcp/README.md`, `tests/x.cpp` (beside the doc), '
           '`libraries/*/x`, `plan/<phase>.md`, `make all`.\n'
           '```\n`libraries/gone` in a fence\n```\n'
           'And `libraries/gone/x.hpp`.\n')

    def run_check(self, allowed, doc=DOC, **extra):
        files = {'libraries/net/tcp/README.md': '', 'design/tests/x.cpp': '',
                 'design/doc.md': doc,
                 'plan/reviews/old.md': '`libraries/gone/x.hpp`\n',  # a record: exempt
                 docs_check.PATH_RATCHET: json.dumps({'allowed': allowed})}
        files.update(extra)
        with tree(files) as root:
            return docs_check.check_paths(root)

    def test_missing_path_fails_with_its_line(self):
        errors = self.run_check([])
        self.assertEqual(len(errors), 1)
        self.assertTrue(errors[0].startswith('design/doc.md:5: `libraries/gone/x.hpp`'))
        self.assertIn('write the path as it is now', errors[0])

    def test_component_relative_path_exists_in_some_component(self):
        doc = 'Keep them in `tests/mutations.json`; not `tests/nowhere.json`.\n'
        errors = self.run_check([], doc=doc, **{'libraries/net/http2/tests/mutations.json': ''})
        self.assertEqual(len(errors), 1)
        self.assertIn('`tests/nowhere.json`', errors[0])

    def test_prune_drops_only_entries_no_longer_missing(self):
        files = {'design/doc.md': '`libraries/gone/a.hpp`\n',
                 docs_check.PATH_RATCHET: json.dumps({'allowed': [
                     'design/doc.md: libraries/gone/a.hpp', 'design/doc.md: libraries/b.hpp']})}
        with tree(files) as root:
            self.assertEqual(docs_check.prune_paths(root), 1)
            with open(os.path.join(root, docs_check.PATH_RATCHET)) as f:
                self.assertEqual(json.load(f)['allowed'], ['design/doc.md: libraries/gone/a.hpp'])

    def test_ratchet_allows_listed_and_fails_stale(self):
        self.assertEqual(self.run_check(['design/doc.md: libraries/gone/x.hpp']), [])
        errors = self.run_check(['design/doc.md: libraries/gone/x.hpp'], doc='nothing\n')
        self.assertEqual(len(errors), 1)
        self.assertIn('no longer missing; remove the entry', errors[0])


PHASE = """# Phase

- [x] Landed: the thing (`thing_test`).
      - [ ] The gap, as A7 writes it: untested on hardware.
- [x] Also landed. partial: the other half is missing.
- [ ] Open, partial: allowed on an unticked item.
- [x] A7: items ticked over `partial:`/`untested` text become sub-items.
- [x] With a list under it:
      - a plain bullet
      - another

      untested: the paragraph after the list is still the item's own text.
- [x] Under a parent
      - [x] A ticked sub-item that is untested.
"""


class Ticks(unittest.TestCase):
    def test_gap_text_under_a_tick(self):
        with tree({'plan/phase-01-x.md': PHASE}) as root:
            errors = docs_check.check_ticks(root, ['plan/phase-01-x.md'])
        lines = [int(e.split(':')[1]) for e in errors]
        self.assertEqual(lines, [5, 8, 14])
        self.assertIn('unticked sub-item', errors[0])  # the remedy

    def test_plain_bullet_is_the_items_text_unless_it_groups_checkboxes(self):
        text = ('- [x] Landed.\n'
                '      - a plain bullet: untested on QEMU.\n'
                '- [x] Fixes:\n'
                '    - Z-5, untested at first:\n'
                '      - [ ] its remainder.\n')
        with tree({'plan/phase-01-x.md': text}) as root:
            errors = docs_check.check_ticks(root, ['plan/phase-01-x.md'])
        self.assertEqual([int(e.split(':')[1]) for e in errors], [1])

    def test_default_scope_is_phase_files_and_upkeep(self):
        gap = '- [x] Done; untested.\n'
        with tree({'plan/phase-02-y.md': gap, 'plan/upkeep.md': gap,
                   'plan/done/phase-01-x.md': gap, 'plan/adhoc/b.md': gap,
                   'plan/history.md': gap}) as root:
            errors = docs_check.check_ticks(root)
        self.assertEqual(sorted(e.split(':')[0] for e in errors),
                         ['plan/phase-02-y.md', 'plan/upkeep.md'])


class Main(unittest.TestCase):
    def test_exit_status_and_summary(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            with good_tree(**{'examples/https/': ''}) as root:
                self.assertEqual(docs_check.main(['--root', root, 'rows']), 1)
            with good_tree() as root:
                self.assertEqual(docs_check.main(['--root', root, 'rows']), 0)
        self.assertTrue(out.getvalue().endswith('docs-check: rows: 0 problems\n'))


if __name__ == '__main__':
    unittest.main()
