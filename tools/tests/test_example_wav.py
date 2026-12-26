"""tools/usage/example_wav.py: the files it makes, the levels it measures, the commands it
shows. Mutations: tools/tests/example_wav_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import sys
import unittest
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'usage'))
import example_wav as ew  # noqa: E402


class ExampleWav(unittest.TestCase):
    def setUp(self):
        folder = ew.folder()
        folder.__enter__()
        self.addCleanup(folder.__exit__, None, None, None)

    def test_a_folder_is_empty_and_goes_away(self):
        before = os.getcwd()
        with ew.folder():
            inside = os.getcwd()
            self.assertEqual(os.listdir(), [])
            Path('x').write_text('x', encoding='utf-8')
        self.assertEqual(os.getcwd(), before)
        self.assertFalse(os.path.exists(inside))

    def test_a_file_has_its_rate_and_its_channels_side_by_side(self):
        ew.write('a.wav', 8000, 0.5, lambda t: (0.5, -0.25))
        rate, first = ew.read('a.wav')
        self.assertEqual((rate, len(first)), (8000, 4000))
        self.assertEqual({round(x, 3) for x in first}, {0.5})

    def test_what_is_too_loud_is_cut(self):
        ew.write('a.wav', 8000, 0.01, lambda t: (2.0,))
        self.assertAlmostEqual(max(ew.read('a.wav')[1]), 32767 / 32768)

    def test_a_level_is_that_of_the_pitch_alone(self):
        ew.write('a.wav', 8000, 1.5, lambda t: (0.5 * ew.tone(t, 440) + 0.05 * ew.tone(t, 450),))
        self.assertAlmostEqual(ew.level('a.wav', 440), -6.02, places=1)
        self.assertAlmostEqual(ew.level('a.wav', 450), -26.02, places=1)
        self.assertLess(ew.level('a.wav', 1000), -80)

    def test_a_pitch_that_does_not_end_whole_hides_no_soft_one(self):
        ew.write('a.wav', 8000, 1.5, lambda t: (0.5 * ew.tone(t, 440.5),))
        self.assertLess(ew.level('a.wav', 520), -80)

    def test_the_first_half_second_does_not_count(self):
        ew.write('a.wav', 8000, 1.5, lambda t: (ew.tone(t, 440) if t < 0.5 else 0.0,))
        self.assertLess(ew.level('a.wav', 440), -100)

    def test_other_samples_than_16_bits_are_refused(self):
        with ew.wave.open('a.wav', 'wb') as f:
            f.setnchannels(1)
            f.setsampwidth(3)
            f.setframerate(8000)
            f.writeframes(bytes(300))
        with self.assertRaises(SystemExit):
            ew.read('a.wav')

    def test_a_command_is_shown_as_typed_and_run_as_given(self):
        for command in ('/bin/echo', '/a b/echo.exe'):
            said = io.StringIO()
            with mock.patch.object(ew, 'COMMAND', [command, 'x y']), \
                    contextlib.redirect_stdout(said), \
                    mock.patch.object(ew.subprocess, 'run',
                                      return_value=mock.Mock(stdout=b'x\r\n', returncode=3)) as run:
                self.assertEqual(ew.show('./echo hello'), 3)
            self.assertEqual(said.getvalue(), '$ ./echo hello\nx\n')
            self.assertEqual(run.call_args.args[0][2],
                             ew.shlex.join([command, 'x y']) + ' hello')

    def test_a_refusal_fails_and_leaves_the_file(self):
        for status, after, good in ((1, 'song', True), (0, 'song', False), (1, '', False)):
            Path('a.wav').write_text('song', encoding='utf-8')

            def program(_line, now=after, returns=status):
                Path('a.wav').write_text(now, encoding='utf-8')
                return returns
            with mock.patch.object(ew, 'show', program):
                if good:
                    ew.show_refused('./x a.wav a.wav', 'a.wav')
                else:
                    self.assertRaises(SystemExit, ew.show_refused, './x a.wav a.wav', 'a.wav')


if __name__ == '__main__':
    unittest.main()
