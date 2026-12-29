"""benchmarks/suite/built.py refuses a server that was not built from the sources that are there,
as a mutation run leaves one behind. A fixture tree only. Mutations:
tools/tests/suite_built_mutations.json."""
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location('built_subject', ROOT / 'benchmarks/suite/built.py')
built = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(built)


class Built(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.servers = Path(tmp.name) / 'servers'
        (self.servers / 'one/src').mkdir(parents=True)
        (self.servers / 'other').mkdir()
        for name in ('build.py', 'one/main', 'one/src/part', 'other/main'):
            (self.servers / name).write_text(name)
        self.program = str(Path(tmp.name) / 'shop')
        self.build()

    def build(self):
        made_from = built.sources('one', self.servers)
        built.forget(self.program)
        Path(self.program).write_text('a program')
        built.note(self.program, 'one', made_from)

    def why_not(self):
        return built.why_not(self.program, self.servers)

    def test_a_server_of_these_sources_is_taken(self):
        self.assertIsNone(self.why_not())
        (self.servers / 'other/main').write_text('changed')
        self.assertIsNone(self.why_not())

    def test_lines_that_end_as_on_windows_are_no_change(self):
        """.NET on Windows writes its lock file so, and git shows no change of it."""
        (self.servers / 'one/main').write_bytes(b'a\nb\n')
        self.build()
        (self.servers / 'one/main').write_bytes(b'a\r\nb\r\n')
        self.assertIsNone(self.why_not())
        (self.servers / 'one/main').write_bytes(b'a\r\n\r\nb\r\n')
        self.assertIn('not built from the sources', self.why_not())

    def test_any_change_of_its_sources_refuses_it_until_it_is_built_again(self):
        def rename():
            (self.servers / 'one/src/part').rename(self.servers / 'one/src/apart')
        for change in (lambda: (self.servers / 'one/main').write_text('one/Main'),
                       lambda: (self.servers / 'one/src/part').write_text(''),
                       lambda: (self.servers / 'one/src/new').write_text(''),
                       lambda: (self.servers / 'build.py').write_text('other options'), rename):
            change()
            self.assertIn('not built from the sources', self.why_not())
            self.build()
            self.assertIsNone(self.why_not())

    def test_sources_that_change_back_after_a_build_refuse_it(self):
        """What a mutation run does."""
        main = self.servers / 'one/main'
        main.write_text('a fault')
        self.build()
        self.assertIsNone(self.why_not())
        main.write_text('one/main')
        self.assertIn('not built from the sources', self.why_not())

    def test_a_program_of_which_nothing_is_known_is_refused(self):
        built.forget(self.program)
        self.assertFalse(Path(self.program).exists())
        Path(self.program).write_text('a program')
        self.assertIn('nothing says', self.why_not())

    def test_what_a_server_needs_in_its_environment_lies_beside_its_sources(self):
        self.assertEqual(built.environment(self.program, self.servers), {})
        (self.servers / 'one/environment.json').write_text('{"A": "0"}')
        self.assertEqual(built.environment(self.program, self.servers), {'A': '0'})
        built.forget(self.program)  # as a server that another tool builds
        self.assertEqual(built.environment(self.program, self.servers), {})

    def test_asked_as_a_program_it_says_why_not(self):
        asked = [sys.executable, ROOT / 'benchmarks/suite/built.py']
        said = subprocess.run([*asked, self.program], capture_output=True, text=True, check=False)
        self.assertEqual((said.returncode, said.stdout), (
            1, '%s was not built from the sources that are there now: build it again\n'
            % self.program))
        built.note(self.program, 'tokio', built.sources('tokio'))
        said = subprocess.run([*asked, self.program], capture_output=True, text=True, check=False)
        self.assertEqual((said.returncode, said.stdout), (0, ''))
        self.assertEqual(subprocess.run(asked, capture_output=True, check=False).returncode, 2)

    def test_conformance_starts_no_such_program(self):
        ran = Path(self.program + '.ran')
        Path(self.program).write_text('#!/bin/sh\ntouch %s\n' % ran)
        Path(self.program).chmod(0o755)
        said = subprocess.run(
            [sys.executable, ROOT / 'benchmarks/suite/conformance.py', self.program],
            capture_output=True, text=True, check=False)
        self.assertEqual(said.returncode, 1)
        self.assertIn('not built from the sources', said.stderr)
        self.assertFalse(ran.exists())


if __name__ == '__main__':
    unittest.main()
