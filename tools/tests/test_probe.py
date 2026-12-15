"""tools/probe.py: its command line. Everything after `--` goes to the program word for
word, options before it included; nothing is compiled here (main's compile and run are
mocked: a run would write build/probe/ in the checkout)."""
import importlib.util
from pathlib import Path
import subprocess
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
s = importlib.util.spec_from_file_location('vtr_probe', TOOLS / 'probe.py')
probe = importlib.util.module_from_spec(s)
s.loader.exec_module(probe)


class Arguments(unittest.TestCase):
    def test_words_after_the_separator_are_the_program_s(self):
        a = probe.parse_args(['f.cpp', '--no-run', '--', '-x', '--no-run', '--', 'y'])
        self.assertEqual((a.file, a.no_run, a.args), ('f.cpp', True, ['-x', '--no-run', '--',
                                                                         'y']))

    def test_options_after_the_file_and_plain_arguments_still_work(self):
        a = probe.parse_args(['f.cpp', 'a', 'b', '--cxx', 'clang'])
        self.assertEqual((a.args, a.cxx), (['a', 'b'], 'clang'))
        a = probe.parse_args(['f.cpp', 'a', '--', '-b'])
        self.assertEqual(a.args, ['a', '-b'])

    def test_main_passes_them_to_the_program(self):
        runs = []

        def fake(cmd, **kw):
            runs.append(cmd)
            return subprocess.CompletedProcess(cmd, 0, '', '')
        with mock.patch.object(probe.subprocess, 'run', fake), \
                mock.patch.object(probe.os, 'makedirs'), \
                mock.patch('builtins.print'):
            self.assertEqual(probe.main(['f.cpp', '-p', 'linux-gcc', '--', '-v', '3']), 0)
        self.assertEqual(runs[-1][1:], ['-v', '3'])
        self.assertTrue(runs[-1][0].endswith('/build/probe/f'))


if __name__ == '__main__':
    unittest.main()
