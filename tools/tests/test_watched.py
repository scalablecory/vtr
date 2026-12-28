"""tools/usage/watched.py, on a shell that makes a key. Mutations:
tools/tests/watched_mutations.json."""
from pathlib import Path
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'usage'))
import watched  # noqa: E402


class Watched(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.folder = Path(directory.name)
        self.key = self.folder / 'key'

    def shows(self, script):
        watched.show_rights(['/bin/sh', '-c', script], self.folder, self.key)

    REFUSES = ('umask 077; : > key; case $(ls -l key) in -rw-------*) echo x > key;; '
               '*) rm key; exit 1;; esac')

    def test_a_key_that_is_right_from_the_start(self):
        self.shows(self.REFUSES)

    def test_a_key_that_is_narrowed_later(self):
        with self.assertRaisesRegex(SystemExit, 'key had the rights .*0o666'):
            self.shows('echo x > key; chmod 600 key')

    def test_a_key_on_a_disk_without_rights(self):
        with self.assertRaisesRegex(SystemExit, 'there for others to read, and it ended with 0'):
            self.shows('umask 077; echo x > key')

    def test_a_refusal_that_leaves_the_key(self):
        with self.assertRaisesRegex(SystemExit, 'there for others to read, and it ended with 1'):
            self.shows(self.REFUSES.replace('rm key; ', ''))

    # A program may write under another name, and give the file its own at the end.
    BESIDE = REFUSES.replace('key', 'key.1.new').replace('new;; ', 'new; mv key.1.new key;; ', 1)

    def test_a_key_that_gets_its_name_at_the_end(self):
        self.shows(self.BESIDE)

    def test_a_key_that_was_open_under_another_name(self):
        with self.assertRaisesRegex(SystemExit, 'key had the rights .*0o666'):
            self.shows('echo x > key.new; chmod 600 key.new; mv key.new key')

    def test_a_refusal_that_leaves_the_other_name(self):
        with self.assertRaisesRegex(SystemExit, 'there for others to read, and it ended with 1'):
            self.shows(self.BESIDE.replace('rm key.1.new; ', ''))

    def test_a_program_that_fails(self):
        with self.assertRaisesRegex(SystemExit, 'it ends with 3'):
            self.shows('umask 077; echo x > key; exit 3')

    def test_a_script_is_not_watched(self):
        script = self.folder / 'script'
        script.write_text('#!/bin/sh\nexit 3\n')
        script.chmod(0o755)
        watched.show_rights([str(script)], self.folder, self.key)

    def test_a_signal_is_passed_on(self):
        ended, _ = watched.rights_at_each_stop(['/bin/sh', '-c', 'kill -USR1 $$; echo x > key'],
                                               self.folder, self.key)
        self.assertEqual(ended, -10)
        self.assertFalse(self.key.exists())


if __name__ == '__main__':
    unittest.main()
