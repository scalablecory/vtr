"""tools/compliance/compliance.py: the cited test cases `cases` checks (in `ci.sh deps`),
over matrices and surveys, and the names it looks them up in."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

_TOOL = Path(__file__).resolve().parents[1] / 'compliance' / 'compliance.py'
_spec = importlib.util.spec_from_file_location('vtr_compliance_tool', _TOOL)
compliance = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(compliance)

MATRIX = '''# RFC 0000

Scope: `x`.

| # | Requirement | Status | Test |
|---|---|---|---|
| 1 | a thing | met | "first case"; "Second" |
| 2 | another | met | "renamed case" |
'''

SURVEY = '''# RFC 0000: behaviours other implementations test

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 1 | a peer's thing | BoGo X | covered | "vtr server signs with %s (%s)" |
| 2 | another | Go Y | covered | "gone from the tree" |
'''


class Names(unittest.TestCase):
    def test_case_names_join_wrapped_literals(self):
        text = 'TEST_CASE("one" " two") {}\nTEST_CASE(\n    "three \\"q\\"") {}\n'
        self.assertEqual(compliance.case_names(text), ['one two', 'three \\"q\\"'])

    def test_check_names_of_a_script(self):
        text = ("check('vtr server signs with %s (%s)' % (k, s), ok)\n"
                'check("double", ok)\n'
                "check('s_client\\'s records', ok)\n"
                'check(name, ok)\n'
                "recheck('not this one', ok)\n")
        self.assertEqual(compliance.check_names(text),
                         ['vtr server signs with %s (%s)', 'double', "s_client's records"])

    def test_a_surveys_test_column_is_its_evidence(self):
        row = {'#': '1', 'behaviour': 'b', 'status': 'covered', 'our test': '"a"; "b"'}
        self.assertEqual(compliance.cited_cases(row), ['a', 'b'])
        row = {'#': '1', 'requirement': 'r', 'status': 'met', 'test': '"c"'}
        self.assertEqual(compliance.cited_cases(row), ['c'])

    def test_a_citation_may_be_part_of_a_name_in_any_case(self):
        self.assertTrue(compliance.cited('Second', ['the second case']))
        self.assertFalse(compliance.cited('third', ['the second case']))

    def test_test_cases_reads_sources_and_component_scripts_not_tools(self):
        with tempfile.TemporaryDirectory() as root:
            files = {'libraries/a/tests/a_test.cpp': 'TEST_CASE("a case") {}\n',
                     'libraries/a/include/vtr/a/t.hpp': 'TEST_CASE("a header case") {}\n',
                     'libraries/a/tests/interop_test.py': "check('a check', ok)\n",
                     'tools/tests/test_x.py': "check('a tool check', ok)\n",
                     'libraries/a/notes.txt': 'TEST_CASE("not source") {}\n'}
            for path, text in files.items():
                p = Path(root) / path
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(text)
            subprocess.run(['git', 'init', '-q'], cwd=root, check=True)
            subprocess.run(['git', 'add', '.'], cwd=root, check=True)
            self.assertEqual(sorted(compliance.test_cases(root)),
                             ['a case', 'a check', 'a header case'])


class Cases(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        d = Path(self.dir.name)
        (d / 'surveys').mkdir()
        (d / 'rfc0000.md').write_text(MATRIX)
        (d / 'README.md').write_text(MATRIX)  # not a matrix
        (d / 'surveys' / 'rfc0000.md').write_text(SURVEY)

    def tearDown(self):
        self.dir.cleanup()

    def run_cases(self, cases):
        out = io.StringIO()
        with patch.object(compliance, 'DIR', self.dir.name), \
                patch.object(compliance, 'ROOT', self.dir.name), \
                patch.object(compliance, 'test_cases', return_value=cases), \
                contextlib.redirect_stdout(out):
            status = compliance.cmd_cases(None)
        return status, out.getvalue()

    def test_a_missing_case_in_a_matrix_and_a_survey_fails(self):
        status, out = self.run_cases(['first case', 'second', 'vtr server signs with %s (%s)'])
        self.assertEqual(status, 1, out)
        self.assertIn('rfc0000.md:8: "renamed case" is no TEST_CASE', out)
        self.assertIn('surveys/rfc0000.md:6: "gone from the tree" is no TEST_CASE', out)
        self.assertNotIn('README.md', out)
        self.assertIn('2 file(s), 2 cited test case(s) missing', out)

    def test_every_cited_case_present_passes(self):
        status, out = self.run_cases(['first case', 'second', 'renamed case',
                                      'vtr server signs with %s (%s)', 'gone from the tree'])
        self.assertEqual(status, 0, out)
        self.assertIn('compliance cases: 2 file(s), ok', out)

    def test_missing_cases_lists_path_line_and_name(self):
        path = os.path.join(self.dir.name, 'rfc0000.md')
        self.assertEqual(compliance.missing_cases([path], ['first case', 'second']),
                         [(path, 8, 'renamed case')])


if __name__ == '__main__':
    unittest.main()
