"""tools/compliance/rfc.py and `compliance.py uncited`: an RFC's sections and requirements, from
texts of the test's own in the form that the RFC Editor gives them. No server is asked: the
cache is a temporary directory, and `curl` a script. Mutations: rfc_mutations.json."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

COMPLIANCE = Path(__file__).resolve().parents[1] / 'compliance'


def load(name, file):
    s = importlib.util.spec_from_file_location(name, COMPLIANCE / file)
    m = importlib.util.module_from_spec(s)
    s.loader.exec_module(m)
    return m


# compliance.py imports `rfc` itself: the test patches that one.
compliance = load('vtr_compliance_uncited', 'compliance.py')
rfc = compliance.rfc

PAGED = '''\
Network Group                                                   A. Writer
Request for Comments: 9999                                   January 2013

                             A Protocol

Abstract

   What it is.  It MUST be short.

Table of Contents

   1. Introduction ....................................................2
   2. Names of Things in a Long Title That Goes on to the Next
      Line ............................................................2
      2.1. Local Names ................................................2
           2.1.1. Deep Names ..........................................3
   Appendix A. More ...................................................3

Writer                       Standards Track                    [Page 1]
\f
RFC 9999                      A Protocol                    January 2013


1.  Introduction

   This is a paragraph that goes over the page, for it has no end where
   the page has one, and a host MUST

Writer                       Standards Track                    [Page 2]
\f
RFC 9999                      A Protocol                    January 2013


   read on.  A second sentence, e.g. This one, is not split.  A host MAY
   be a link-
   local one.  See RFC 1.

   A list of steps:

   1. Introduction of the first, which SHOULD be done:

   2.  Another item.

2.  Names of Things in a Long Title That Goes on to the Next Line

   A name that ends in ".local." MUST be sent there.  "LOCAL" has none.

2.1.  Local Names

   Nothing is said (MUST-7).

      2.1.1.  Deep Names

   It is REQUIRED here (MAY-3).

Appendix A.  More

   A.1.  Heading in the Text

A.1.  First

   This MUST NOT be.

A.2.  Second

   It is OPTIONAL.

Author's Address

   Nowhere, but SHOULD be found.

Writer                       Standards Track                    [Page 3]
'''

OLD = '''\
1. FIRST

A server must answer.  It answers.

2. SECOND
Unindented text in the old way, where
3. is no heading, for no blank line is before 4.

3. THIRD

Fields            one and two

It may wait.

9. An item of a list, whose number does not come next.
'''


class Fixture(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.root = Path(d.name)
        self.cache = self.root / 'cache' / 'vtr' / 'rfc'
        self.cache.mkdir(parents=True)
        for number, text in ((9999, PAGED), (900, OLD)):
            (self.cache / ('rfc%d.txt' % number)).write_text(text)
        # A curl that fails: a test that needs one writes its own.
        self.curl('echo "curl: (22) 404" >&2; exit 22\n')
        p = patch.dict(os.environ, {
            'XDG_CACHE_HOME': str(self.root / 'cache'),
            'PATH': '%s:%s' % (self.root / 'bin', os.environ['PATH'])})
        p.start()
        self.addCleanup(p.stop)

    def curl(self, script):
        (self.root / 'bin').mkdir(exist_ok=True)
        (self.root / 'bin' / 'curl').write_text('#!/bin/sh\n' + script)
        (self.root / 'bin' / 'curl').chmod(0o755)

    def run_rfc(self, *args):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            status = rfc.main(list(args))
        return status, out.getvalue()


class Sections(Fixture):
    def names(self, number):
        return [n or t for n, t, _ in rfc.sections(rfc.text_of(number))]

    def test_the_headings_are_found_and_the_contents_and_lists_are_none(self):
        self.assertEqual(self.names(9999), [
            '', 'Abstract', 'Table of Contents', '1', '2', '2.1', '2.1.1', 'A', 'A.1', 'A.2',
            "Author's Address"])

    def test_an_old_text_without_indentation(self):
        self.assertEqual(self.names(900), ['', '1', '2', '3'])
        self.assertIn('3. is no heading', self.run_rfc('900', '--section', '2')[1])

    def test_a_section_is_printed_word_for_word_without_those_below_it(self):
        status, out = self.run_rfc('9999', '--section', '2')
        self.assertEqual((status, out), (0, (
            '2 Names of Things in a Long Title That Goes on to the Next Line\n\n'
            '   A name that ends in ".local." MUST be sent there.  "LOCAL" has none.\n')))
        self.assertIn('This MUST NOT be', self.run_rfc('rfc9999', '--section', 'A.1')[1])
        self.assertIn('Nowhere', self.run_rfc('9999', '--section', "author's address")[1])

    def test_a_section_goes_over_the_page(self):
        out = self.run_rfc('9999', '--section', '1')[1]
        self.assertIn('and a host MUST\n   read on.', out)
        self.assertNotIn('Standards Track', out)
        self.assertNotIn('January', out)

    def test_a_section_that_is_not_there(self):
        status, out = self.run_rfc('9999', '--section', '7')
        self.assertEqual(status, 1)
        self.assertIn('RFC 9999 has no section 7; it has Abstract, Table of Contents, 1, 2, ', out)

    def test_what_may_follow_a_number(self):
        for before, number, may in (
                (None, '1', True), (None, '2', False), ('1', '2', True), ('1', '1.1', True),
                ('1', '1.2', False), ('1.4.2', '1.5', True), ('1.4.2', '2', True),
                ('1.4.2', '1.4.3', True), ('1.4.2', '1.4.4', False), ('1.4.2', '3', False),
                ('9', 'A', True), ('9.2', 'A', True), ('A', 'A.1', True), ('A.2', 'B', True),
                ('A.2', 'C', False), ('A.2', 'A.3', True), ('2', '3.1', False)):
            with self.subTest((before, number)):
                self.assertEqual(bool(rfc.follows(number, before)), may)


class Words(Fixture):
    def test_each_requirement_with_the_word_comes_after_its_section(self):
        status, out = self.run_rfc('9999', 'LOCAL')
        self.assertEqual(status, 0)
        self.assertEqual(out, (
            '1 Introduction\n'
            '    A host MAY be a link-local one.\n'
            '2 Names of Things in a Long Title That Goes on to the Next Line\n'
            '    A name that ends in ".local." MUST be sent there.\n'
            'rfc.py: RFC 9999: 2 sentence(s) with "LOCAL" and a requirement\n'))

    def test_any_takes_the_sentences_without_a_requirement(self):
        out = self.run_rfc('9999', 'local', '--any')[1]
        self.assertIn('    "LOCAL" has none.\n', out)
        self.assertIn('4 sentence(s) with "local"\n', out)

    def test_a_sentence_goes_over_the_page_and_an_abbreviation_ends_none(self):
        text = rfc.text_of(9999)
        section = next(s for s in rfc.sections(text) if s[0] == '1')
        self.assertEqual(rfc.sentences(section[2]), [
            'This is a paragraph that goes over the page, for it has no end where the page has '
            'one, and a host MUST read on.',
            'A second sentence, e.g. This one, is not split.', 'A host MAY be a link-local one.',
            'See RFC 1.', 'A list of steps:',
            '1. Introduction of the first, which SHOULD be done:', '2. Another item.'])

    def test_small_letters_count_only_in_an_old_text_without_capitals(self):
        status, out = self.run_rfc('900', 'server')
        self.assertEqual(status, 0)
        self.assertIn('    A server must answer.\n', out)
        self.assertIn('; it is older than RFC 2119 and has no MUST in capitals, so "must" counts '
                      'too\n', out)
        (self.cache / 'rfc900.txt').write_text(OLD + '\nIt MUST end.\n')
        status, out = self.run_rfc('900', 'server')
        self.assertEqual((status, out),
                         (1, 'rfc.py: RFC 900: 0 sentence(s) with "server" and a requirement\n'))
        (self.cache / 'rfc3000.txt').write_text(OLD)
        self.assertEqual(self.run_rfc('3000', 'server')[0], 1)

    def test_a_word_or_a_section_is_needed_and_not_both(self):
        for args in (['9999'], ['9999', 'x', '--section', '1']):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                rfc.main(args)


class Fetch(Fixture):
    def test_a_text_is_fetched_once_and_says_nothing_of_its_user(self):
        self.curl('echo "$@" >> %s/asked\n'
                  'while [ "$1" != -o ]; do shift; done\n'
                  'echo "It MUST come." > "$2"\n' % self.root)
        for _ in range(2):
            self.assertEqual(self.run_rfc('77', 'come')[0], 0)
        asked = (self.root / 'asked').read_text().splitlines()
        self.assertEqual(len(asked), 1)
        words = asked[0].split()
        self.assertEqual(words[0], '-q')  # curl reads a ~/.curlrc unless this comes first
        self.assertEqual(words[-1], 'https://www.rfc-editor.org/rfc/rfc77.txt')
        self.assertEqual([w for w in words if w in ('-A', '-H', '-u', '-b', '-e')], [])
        self.assertEqual(sorted(f.name for f in self.cache.iterdir()),
                         ['rfc77.txt', 'rfc900.txt', 'rfc9999.txt'])

    def test_a_failure_leaves_nothing_in_the_cache(self):
        status, out = self.run_rfc('78', 'x')
        self.assertEqual((status, out), (2, '[FAIL] RFC 78: curl: (22) 404\n'))
        self.assertEqual(sorted(f.name for f in self.cache.iterdir()),
                         ['rfc900.txt', 'rfc9999.txt'])

    def test_a_machine_without_curl_is_told(self):
        with patch.dict(os.environ, {'PATH': str(self.root)}):
            status, out = self.run_rfc('78', 'x')
        self.assertEqual(status, 2)
        self.assertIn('[FAIL] RFC 78: curl: ', out)


class Uncited(Fixture):
    HEAD = '| # | Section | Level | Requirement | Status | Code | Test |\n' \
           '|---|---|---|---|---|---|---|\n'

    def setUp(self):
        super().setUp()
        self.dir = self.root / 'matrices'
        self.dir.mkdir()

    def uncited(self, *cells, head=HEAD, name='rfc9999'):
        (self.dir / (name + '.md')).write_text(head + ''.join(
            '| %d | %s | MUST | r | met | c | t |\n' % (n, c) for n, c in enumerate(cells, 1)))
        with contextlib.redirect_stdout(io.StringIO()) as out, \
                patch.object(compliance, 'DIR', str(self.dir)), \
                patch.object(sys, 'argv', ['compliance.py', 'uncited', name]):
            status = compliance.main()
        return status, out.getvalue()

    def sections(self, *cells, **kwargs):
        out = self.uncited(*cells, **kwargs)[1].splitlines()
        return [l.split()[0].rstrip(':') for l in out[:-1]]

    def test_the_sections_that_no_row_names_are_listed(self):
        every = ['Abstract', '1', '2', '2.1', '2.1.1', 'A.1', 'A.2', "Author's"]
        self.assertEqual(self.sections('7'), every)
        self.assertEqual(self.sections('1, 2', 'A.2'),
                         ['Abstract', '2.1', '2.1.1', 'A.1', "Author's"])
        self.assertEqual(self.sections('A.1-A.2'), [s for s in every if s[:2] != 'A.'])
        status, out = self.uncited('1, 2')
        self.assertEqual(status, 0)
        self.assertIn('A.1 First: 1, the first: This MUST NOT be.\n', out)
        self.assertIn('rfc9999: 6 of the 8 sections with a requirement are in no row', out)

    def test_a_section_of_another_rfc_is_none_of_this_one(self):
        self.assertIn('2', self.sections('RFC 1123 2', '1'))
        self.assertNotIn('2', self.sections('RFC 1123 5; 2'))
        self.assertNotIn('2', self.sections('RFC 9999 2', '1'))

    def test_a_requirement_s_id_cites_it(self):
        head = self.HEAD.replace('Section', 'ReqID')
        self.assertNotIn('2.1.1', self.sections('MAY-3', head=head))
        self.assertIn('2.1.1', self.sections('MAY-4', head=head))

    def test_a_matrix_of_no_rfc_and_a_text_that_cannot_be_had(self):
        self.assertEqual(self.uncited('1', name='virtio')[1],
                         'virtio: no RFC, so its text is not looked up\n')
        self.assertEqual(self.uncited('1', name='rfc78')[0], 2)

    def test_a_matrix_that_names_no_section_is_left_out_and_said(self):
        for cells in (('opening',), ('RFC 1123 2', '')):
            self.assertEqual(self.uncited(*cells), (
                0, 'rfc9999: left out, for no row of it names a section\n'))


if __name__ == '__main__':
    unittest.main()
