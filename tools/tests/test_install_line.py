"""install_line.py: what the line that somebody pastes says, read as PowerShell reads it. Windows is
not asked."""
import contextlib
import hashlib
import io
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HYPERV = pathlib.Path(__file__).resolve().parents[2] / 'tools/hyperv'
sys.path[:0] = [str(HYPERV)]
import install_line  # noqa: E402


def words_of(line):
    """The words of a command, '...' with '' for one quote."""
    return [plain or word.replace("''", "'") for word, plain in
            re.findall(r"'((?:[^']|'')*)'|([^\s']+)", line)]


class Line(unittest.TestCase):
    def setUp(self):
        self.home = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory()))
        said = subprocess.CompletedProcess([], 0, "pc\\an o'user\nC:\\it's home\n")
        for where, name, value in (
                (install_line.subprocess, 'run', mock.Mock(return_value=said)),
                (install_line.hv_run, 'wsl_path', lambda windows: self.home / windows[3:])):
            self.enterContext(mock.patch.object(where, name, value))

    def line(self, *options):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            install_line.main(options)
        self.assertEqual(out.getvalue().count('\n'), 1)
        return out.getvalue()

    def inner(self, line):
        """The command that the elevated program gets, and the words for the installer."""
        start, program, options, verb, how = words_of(line)
        self.assertEqual((start, verb, how), ('Start-Process', '-Verb', 'RunAs'))
        self.assertEqual(program, install_line.POWERSHELL)
        options, command, rest = options.split('"')
        self.assertEqual(rest, '')
        self.assertEqual(options.split(), ['-NoProfile', '-NonInteractive', '-ExecutionPolicy',
                                           'Bypass', '-Command'])
        return command, words_of(command.partition('GetString($b))) ')[2].partition('} catch')[0])

    def test_it_has_all_that_the_installer_asks(self):
        command, words = self.inner(self.line())
        copies = self.home / "it's home\\vtr-install"
        self.assertEqual({path.name for path in copies.iterdir()},
                         {'install.ps1', *(name for _, name, _ in install_line.RUNNERS)})
        for _, name, runner in install_line.RUNNERS:
            self.assertEqual((copies / name).read_bytes(), runner.read_bytes())
        installer = (copies / 'install.ps1').read_bytes()
        self.assertEqual(installer, (HYPERV / 'install.ps1').read_bytes())
        self.assertIn("-ne '%s')" % hashlib.sha256(installer).hexdigest(), command)
        self.assertEqual(words[:4], ['-From', "C:\\it's home\\vtr-install", '-User',
                                     "pc\\an o'user"])
        self.assertEqual(words[4:6], ['-HyperV', hashlib.sha256(
            (HYPERV / 'runner.ps1').read_bytes()).hexdigest()])
        asked = re.findall(r'^  \[Parameter\(Mandatory\)\]\[string\]\$(\w+)', installer.decode(),
                           re.M)
        self.assertTrue(asked)
        self.assertEqual({'-' + name for name in asked}, set(words[::2]))

    def test_both_runners_open_what_the_user_put_there_in_one_way(self):
        shared = re.compile(r"^# Windows' own calls.*?(?=^function read_request)", re.M | re.S)
        parts = [shared.search(runner.read_text())[0] for _, _, runner in install_line.RUNNERS]
        self.assertEqual(len(parts), 2)
        self.assertIn('function open_put', parts[0])
        self.assertTrue(parts[0] == parts[1])
        for _, _, runner in install_line.RUNNERS:  # and nothing else opens a file there
            text = runner.read_text().partition(parts[0])[2]
            # Of this one only whether it is there is asked.
            self.assertLessEqual(set(re.findall(r'\bin\\\S*', text)), {'in\\$($request.id).stop"'})

    def test_nothing_runs_before_the_place_of_modules_is_set(self):
        command, _ = self.inner(self.line())
        first, second = command.split('; ')[:2]
        self.assertRegex(first, r"^\$env:PSModulePath=\[Environment\]::SystemDirectory\+'[^']*'$")
        self.assertTrue(second.startswith('try {$b=[IO.File]'), second)

    def test_the_other_line_removes_with_the_reviewed_runners(self):
        _, installs = self.inner(self.line())
        _, removes = self.inner(self.line('--remove'))
        self.assertNotIn('-Remove', installs)
        self.assertEqual(removes, installs + ['-Remove'])

    def test_a_name_that_would_end_the_command_is_refused(self):
        for mark in '"\u2019':
            with self.assertRaises(install_line.Cannot):
                install_line.line_for('C:\\in', 'pc\\a%sb' % mark)


if __name__ == '__main__':
    unittest.main()
