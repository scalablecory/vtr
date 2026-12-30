"""hv_run.py against a stand-in for the elevated runner, in folders of the test's own."""
import contextlib
import importlib.util
import io
import itertools
import json
import os
from pathlib import Path
import re
import signal
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[2]
_SPEC = importlib.util.spec_from_file_location('hv_run', ROOT / 'tools' / 'hyperv' / 'hv_run.py')
hv_run = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(hv_run)


class HvRun(unittest.TestCase):
    def setUp(self):
        held = tempfile.TemporaryDirectory()
        self.addCleanup(held.cleanup)
        self.runner = Path(held.name, 'runner')
        self.inbox = Path(held.name, 'inbox')
        (self.runner / 'out').mkdir(parents=True)
        # As PowerShell writes it, with a byte order mark.
        (self.runner / 'config.json').write_text('{"inbox": "C:\\\\in"}', encoding='utf-8-sig')
        self.image = Path(held.name, 'a.vhdx')
        self.image.write_bytes(b'vhdxfile, and more')
        self.request = None
        self.sent = None
        locks = mock.patch.object(hv_run, 'LOCKS', held.name)  # a real run has the others
        locks.start()
        self.addCleanup(locks.stop)

    def run_tool(self, *options, said='', ok=True, refuse=False, image=True):
        def start(machine):
            self.machine = machine
            self.request = json.loads((self.inbox / 'request.json').read_text())
            if image:
                self.sent = (self.inbox / self.request['image']).read_bytes()
            files = self.runner / 'out' / ('' if refuse else self.request['id'])
            files.mkdir(exist_ok=True)
            if not refuse:
                (files / 'console.txt').write_text(said)
            self.answer = files / 'result.json'

        def later(_seconds):
            self.answer.write_text(json.dumps({'ok': ok}), encoding='utf-8-sig')

        out = io.StringIO()
        with mock.patch.object(hv_run, 'wsl_path', return_value=self.inbox), \
                mock.patch.object(hv_run.time, 'sleep', later), \
                contextlib.redirect_stdout(out):
            status = hv_run.main([*[str(self.image)] * image, '--runner', str(self.runner),
                                  *options], start)
        return status, out.getvalue()

    def test_a_windows_path_is_found_from_wsl(self):
        self.assertEqual(hv_run.wsl_path('C:\\Users\\a b\\in'), Path('/mnt/c/Users/a b/in'))
        with self.assertRaises(SystemExit):
            hv_run.wsl_path('\\\\server\\share')

    def test_the_request_says_what_was_asked_and_the_image_does_not_stay(self):
        status, _ = self.run_tool('--seconds', '7', '--network', '--cores', '2', '--until', 'x',
                                  '--event', '3:reset')
        self.assertEqual(status, 0)
        self.assertEqual(self.sent, b'vhdxfile, and more')
        name = self.request.pop('id')
        self.assertEqual(self.request, {
            'image': name + '.vhdx', 'seconds': 7, 'until': ['x'], 'network': True,
            'memory_mb': 512, 'cores': 2, 'events': [{'at': 3, 'do': 'reset'}]})
        self.assertFalse((self.inbox / (name + '.vhdx')).exists())

    def test_a_check_asks_for_an_answer_and_sends_no_image(self):
        status, said = self.run_tool('--check', image=False)
        self.assertEqual(status, 0)
        self.assertEqual(self.request, {'id': self.request['id'], 'check': True})
        self.assertIn('{"ok": true}', said)
        for words in ([], ['a.vhdx', '--check']):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                hv_run.parse(words)

    def test_each_machine_has_its_own_folder_and_task(self):
        folders = [hv_run.parse(['a.vhdx', '--machine', name]).runner for name in hv_run.MACHINES]
        self.assertEqual([path.name for path in folders], ['vtr-hyperv', 'vtr-hyperv-databases'])
        for name, task in (('vtr-test', r'\vtr\hyperv-runner'),
                           ('vtr-databases', r'\vtr\hyperv-databases')):
            with mock.patch.object(hv_run.subprocess, 'run') as run:
                hv_run.start_task(name)
            self.assertEqual(run.call_args.args[0][-1], task)

    def test_a_runner_for_the_other_machine_is_not_asked(self):
        with self.assertRaisesRegex(SystemExit, 'is for None'):  # one from before there were two
            self.run_tool('--machine', 'vtr-databases')
        self.assertIsNone(self.request)
        (self.runner / 'config.json').write_text('{"inbox": "C:\\\\in", "vm": "vtr-databases"}')
        self.run_tool('--machine', 'vtr-databases')
        self.assertEqual(self.machine, 'vtr-databases')

    def busy(self, *options, **how):
        """Whether a run with `options` finds the machine taken, and asks the runner for nothing."""
        self.request = None
        with mock.patch.object(hv_run, 'PATIENCE_S', 0), \
                contextlib.redirect_stderr(io.StringIO()) as said:
            status, _ = self.run_tool(*options, **how)
        if status != hv_run.IN_USE:
            return False
        self.assertRegex(hv_run.words_in(said.getvalue()),
                         r'^vtr-\w+ is in use since \d\d:\d\d \(process \d+\)$')
        self.assertIsNone(self.request)
        return True

    def test_one_run_at_a_time_has_the_machine_of_a_name(self):
        with hv_run.hold('vtr-test'):
            self.assertTrue(self.busy())
            self.assertTrue(self.busy('--check', image=False))
        self.assertFalse(self.busy())
        with hv_run.hold('vtr-databases'):  # which runs beside it
            self.assertFalse(self.busy())

    def test_a_run_says_since_when_it_waits_until_the_other_has_ended(self):
        with mock.patch.object(hv_run.time, 'strftime', return_value='12:41'):
            other, waits = hv_run.hold('vtr-test'), []

        def sleep(_seconds):
            waits.append(1)
            if len(waits) == 2:
                other.close()
        with mock.patch.object(hv_run.time, 'sleep', sleep), \
                contextlib.redirect_stderr(io.StringIO()) as said:
            hv_run.hold('vtr-test').close()
        self.assertEqual((len(waits), said.getvalue()), (
            2, 'waiting for another program: vtr-test is in use since 12:41 (process %d); 120 s at '
               'most\n' % os.getpid()))

    def child(self, code, **options):
        """This program with `code` after its own, as a process that has the machine's lock."""
        begin = ('import importlib.util, json, pathlib, sys, time\n'
                 'spec = importlib.util.spec_from_file_location("hv_run", sys.argv[1])\n'
                 'hv_run = importlib.util.module_from_spec(spec)\n'
                 'spec.loader.exec_module(hv_run)\n'
                 'hv_run.LOCKS, hv_run.PATIENCE_S = sys.argv[2], 0\n')
        its = hv_run.started([sys.executable, '-c', begin + code, hv_run.__file__, hv_run.LOCKS,
                              str(self.image), '--runner', str(self.runner)], 'vtr-test',
                             patience=0, stdout=subprocess.PIPE, text=True, **options)
        self.addCleanup(its.stdout.close)
        self.addCleanup(its.wait)
        self.addCleanup(its.kill)
        return its

    def test_a_run_keeps_the_machine_that_its_caller_took_until_it_ends(self):
        """Its caller has the lock no more, and may have ended."""
        its = self.child('args = hv_run.parse(sys.argv[3:])\n'
                         'with hv_run.hold(args.machine, args.held):\n'
                         '    print("has it", flush=True)\n'
                         '    sys.stdin.read()\n', stdin=subprocess.PIPE)
        self.assertEqual(its.stdout.readline(), 'has it\n')
        self.assertTrue(self.busy())
        its.stdin.close()
        self.assertEqual(its.wait(20), 0)
        self.assertFalse(self.busy())

    def test_a_signal_ends_a_run_that_waits_and_takes_its_image_away(self):
        """Twice, as an impatient person sends it."""
        for sig in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT):
            its = self.child('inbox = pathlib.Path(%r)\n'
                             'hv_run.wsl_path = lambda _: inbox\n'
                             'def start(_):\n'
                             '    print(next(inbox.glob("*.vhdx")).name, flush=True)\n'
                             'sys.exit(hv_run.as_program(sys.argv[3:], start))\n' %
                             str(self.inbox))
            with self.subTest(sig):
                name = its.stdout.readline().strip()  # the runner never begins it
                self.assertRegex(name, r'^r\d+-%d\.vhdx$' % its.pid)
                its.send_signal(sig)
                its.send_signal(sig)
                self.assertEqual(its.wait(5), 128 + sig)
                self.assertEqual([each.name for each in self.inbox.iterdir()], ['request.json'])

    def test_an_image_that_the_runner_just_copies_is_taken_away_after_that(self):
        image, tries = mock.Mock(), []

        def unlink(missing_ok):
            tries.append(missing_ok)
            if len(tries) < 3:
                raise PermissionError
        image.unlink = unlink
        with mock.patch.object(hv_run.time, 'sleep'):
            hv_run.take_away(image)
        self.assertEqual(tries, [True] * 3)
        with mock.patch.object(hv_run, 'BEGINS_S', -1), \
                contextlib.redirect_stderr(io.StringIO()) as said:
            image.unlink = mock.Mock(side_effect=PermissionError('its reader'))
            hv_run.take_away(image)
        self.assertIn('stays: its reader', said.getvalue())

    def ignored(self, folder, result):
        """A run that the runner does not begin, beside one in `folder`: its status and words."""
        path = self.runner / 'out' / folder
        path.mkdir()
        if result:
            (path / 'result.json').write_text('{}')
        clock = itertools.count(0, 10)
        inbox = mock.patch.object(hv_run, 'wsl_path', return_value=self.inbox)
        with inbox, contextlib.redirect_stderr(io.StringIO()) as said, \
                mock.patch.object(hv_run.time, 'sleep'), \
                mock.patch.object(hv_run.time, 'monotonic', lambda: next(clock)):
            try:
                status = hv_run.main([str(self.image), '--runner', str(self.runner)],
                                     lambda _: None)
            except SystemExit as why:
                return str(why), said.getvalue()
        self.assertEqual(list(self.inbox.glob('*.vhdx')), [])
        return status, said.getvalue()

    def test_a_machine_of_a_run_without_a_lock_is_told_by_its_folder(self):
        """Windows ignores the start, so nothing begins."""
        status, said = self.ignored('r1500000000-7', result=False)
        self.assertEqual(status, hv_run.IN_USE)
        self.assertRegex(hv_run.words_in(said),
                         r'^vtr-test is in use since \d\d:\d\d \(run r1500000000-7\)$')

    def test_a_run_that_is_over_is_not_the_reason(self):
        status, _ = self.ignored('r1500000000-7', result=True)
        self.assertEqual(status, 'hv_run: no result in time; is another run going on?')

    def test_a_run_has_begun_with_its_folder_and_an_earlier_one_is_not_it(self):
        earlier = self.runner / 'out' / 'r1-7'
        earlier.mkdir()
        known = {str(earlier / 'console.txt')}
        self.assertFalse(hv_run.began(self.runner, 7, known))
        (self.runner / 'out' / 'r2-17').mkdir()
        self.assertFalse(hv_run.began(self.runner, 7, known))
        (self.runner / 'out' / 'r3-7').mkdir()
        self.assertTrue(hv_run.began(self.runner, 7, known))

    def test_a_console_that_nobody_connects_is_asked_for(self):
        self.run_tool('--console-closed')
        self.assertIs(self.request['console_closed'], True)

    def picture(self, raw):
        """The run whose picture is `raw`: its status, what it said and the folder it filled."""
        folder = self.runner / 'pictures'
        real = hv_run.run

        def run(*args):
            ended, files = real(*args)
            (files / 'screen-1-2x2.rgb565').write_bytes(raw)
            return ended, files
        with mock.patch.object(hv_run, 'run', run):
            return *self.run_tool('--screens', str(folder)), folder

    def test_a_length_beside_the_pixels_is_found_and_named(self):
        pixels = bytes.fromhex('00f8 e007 1f00 ffff')
        self.assertEqual(hv_run.find_pixels(pixels, 8), (pixels, 'the pixels alone'))
        for four, what in (('0000000c', 'the length of all bytes, big-endian'),
                           ('00000008', 'the length of the pixels, big-endian'),
                           ('0c000000', 'the length of all bytes, little-endian'),
                           ('08000000', 'the length of the pixels, little-endian')):
            four = bytes.fromhex(four)
            self.assertEqual(hv_run.find_pixels(four + pixels, 8),
                             (pixels, what + ', before them'))
            self.assertEqual(hv_run.find_pixels(pixels + four, 8), (pixels, what + ', after them'))

    def test_bytes_that_nothing_explains_are_not_guessed_at(self):
        length = bytes.fromhex('0000000c')
        for raw, why in ((b'', '0 bytes for 8'), (bytes(7), '7 bytes for 8'),
                         (bytes(10), '10 bytes for 8'), (length + bytes(9), '13 bytes for 8'),
                         (bytes(12), 'and no length'),
                         (length + bytes(4) + length, 'at both ends')):
            pixels, how = hv_run.find_pixels(raw, 8)
            self.assertIsNone(pixels)
            self.assertIn(why, how)
        status, out, folder = self.picture(bytes(range(12)))
        self.assertEqual(status, 1)
        self.assertIn('first 00 01 02 03 04 05 06 07, last 04 05 06 07 08 09 0a 0b', out)
        self.assertEqual([p.name for p in folder.iterdir()], ['screen-1-2x2.rgb565'])
        self.assertEqual((folder / 'screen-1-2x2.rgb565').read_bytes(), bytes(range(12)))

    def test_the_pictures_become_png_files(self):
        # Two rows of two pixels: red, green; blue, white.
        raw = bytes.fromhex('00f8 e007 1f00 ffff')
        status, out, folder = self.picture(bytes.fromhex('0000000c') + raw)
        self.assertEqual(status, 0)
        self.assertIn('%s (the length of all bytes, big-endian, before them)' % (
            folder / 'screen-1.png'), out)
        data = (folder / 'screen-1.png').read_bytes()
        self.assertEqual(data[:8], b'\x89PNG\r\n\x1a\n')
        self.assertEqual(struct.unpack('>IIBB', data[16:26]), (2, 2, 8, 2))
        size = struct.unpack('>I', data[33:37])[0]
        self.assertEqual(data[37:41], b'IDAT')
        self.assertEqual(zlib.decompress(data[41:41 + size]).hex(' ', 1),
                         '00 ff 00 00 00 ff 00 00 00 00 ff ff ff ff')
        with self.assertRaises(ValueError):
            hv_run.png(2, 2, raw[:-1])

    def test_each_action_is_done_and_described(self):
        folder = ROOT / 'tools' / 'hyperv'
        script = (folder / 'runner.ps1').read_text()
        listed = re.search(r"^\$actions = ((?:'[a-z-]+',?\s+)+)", script, re.M)[1]
        actions = re.findall(r"'([a-z-]+)'", listed)
        self.assertEqual(actions, sorted(set(actions), key=actions.index))
        done = re.findall(r"^    '([a-z-]+)' \{", script[script.index('function do_event'):], re.M)
        self.assertEqual(sorted(actions), sorted(done))
        table = re.findall(r'^\| `([a-z-]+)` \|', (folder / 'README.md').read_text(), re.M)
        self.assertEqual(sorted(actions), sorted(table))

    def test_what_was_expected_and_not_said_fails(self):
        self.assertEqual(self.run_tool('--expect', 'demo ok', said='demo ok\n')[0], 0)
        status, out = self.run_tool('--expect', 'demo ok', said='demo\n')
        self.assertEqual(status, 1)
        self.assertIn('not said: demo ok', out)

    def test_a_run_that_failed_and_a_refused_request_fail(self):
        self.assertEqual(self.run_tool(ok=False)[0], 1)
        self.assertEqual(self.run_tool(ok=False, refuse=True)[0], 1)

    def test_an_earlier_refusal_is_not_taken_for_this_run(self):
        (self.runner / 'out' / 'result.json').write_text('{"ok": false}')
        self.assertEqual(self.run_tool()[0], 0)

    def test_no_runner_is_said_so(self):
        (self.runner / 'config.json').unlink()
        with self.assertRaises(SystemExit) as stopped:
            self.run_tool()
        self.assertIn('no runner', str(stopped.exception))


if __name__ == '__main__':
    unittest.main()
