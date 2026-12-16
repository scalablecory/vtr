"""tools/screenshots/screenshots.py: the traffic driver, the traffic itself, the
captions, the build note, the page's rendering and crop, and the refusal without an
optimizer, on fixtures (no QEMU run). Mutations: tools/tests/screenshots_mutations.json."""
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'screenshots.py'
_SPEC = importlib.util.spec_from_file_location('vtr_screenshots', _PATH)
shots = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(shots)
png = shots.png

TRAFFIC = [
    ('h1', ('GET', '/', None, 200, None)),
    ('h2', [('GET', '/a', None, 200, None), ('POST', '/b', {'n': 1}, 201, None)]),
    ('h1', ('GET', '/fail', None, 500, 'fail.html')),
]


class Recorder:
    """Fake clients answering each request with the status it wants, unless told."""

    def __init__(self, traffic, wrong=None):
        self.wanted = {}
        for _, what in traffic:
            for request in (what if isinstance(what, list) else [what]):
                self.wanted[request[1]] = request[3]
        self.wrong = wrong or {}
        self.calls = []

    def status(self, path):
        return self.wrong.get(path, self.wanted[path])

    def h1(self, method, path, body):
        self.calls.append(('h1', method, path, body))
        return self.status(path), 'body of ' + path

    def h2(self, batch):
        self.calls.append(('h2', batch))
        return [self.status(path) for _, path, _ in batch]


class DriveTest(unittest.TestCase):
    def test_steps_run_in_order_and_h2_requests_go_as_one_batch(self):
        fake = Recorder(TRAFFIC)
        pauses = []
        shots.drive(TRAFFIC, fake.h1, fake.h2, pause=lambda: pauses.append(1))
        self.assertEqual(fake.calls, [
            ('h1', 'GET', '/', None),
            ('h2', [('GET', '/a', None), ('POST', '/b', {'n': 1})]),
            ('h1', 'GET', '/fail', None)])
        self.assertEqual(len(pauses), 3)

    def test_the_bodies_asked_for_are_kept(self):
        fake = Recorder(TRAFFIC)
        kept = shots.drive(TRAFFIC, fake.h1, fake.h2, pause=lambda: None)
        self.assertEqual(kept, {'fail.html': 'body of /fail'})

    def test_a_wrong_h1_status_stops_the_run(self):
        fake = Recorder(TRAFFIC, wrong={'/': 503})
        with self.assertRaisesRegex(RuntimeError, r"h1 GET /: 503, wanted 200"):
            shots.drive(TRAFFIC, fake.h1, fake.h2, pause=lambda: None)
        self.assertEqual(len(fake.calls), 1)

    def test_a_wrong_status_in_an_h2_batch_stops_the_run(self):
        fake = Recorder(TRAFFIC, wrong={'/b': 400})
        with self.assertRaisesRegex(RuntimeError, r"h2 POST /b: 400, wanted 201"):
            shots.drive(TRAFFIC, fake.h1, fake.h2, pause=lambda: None)

    def test_an_undecoded_h2_status_stops_the_run(self):
        fake = Recorder(TRAFFIC, wrong={'/a': None})
        with self.assertRaisesRegex(RuntimeError, r"h2 GET /a: None"):
            shots.drive(TRAFFIC, fake.h1, fake.h2, pause=lambda: None)


class TrafficTest(unittest.TestCase):
    """What the README's console picture must show, held by the traffic itself."""

    def requests(self, kind):
        return [r for k, what in shots.TRAFFIC if k == kind
                for r in (what if k == 'h2' else [what])]

    def test_the_versions_alternate(self):
        kinds = [kind for kind, _ in shots.TRAFFIC]
        self.assertTrue(all(a != b for a, b in zip(kinds, kinds[1:])), kinds)

    def test_http2_sends_several_requests_at_once(self):
        self.assertTrue(any(k == 'h2' and len(what) >= 2 for k, what in shots.TRAFFIC))

    def test_both_versions_post_json_and_one_is_refused(self):
        for kind in ('h1', 'h2'):
            self.assertIn(201, [r[3] for r in self.requests(kind) if r[0] == 'POST'])
        self.assertIn(400, [r[3] for r in self.requests('h1')])

    def test_the_failing_routes_are_kept_for_the_pages(self):
        kept = {r[1]: r[4] for r in self.requests('h1') if r[4]}
        self.assertEqual(kept, {'/fail': 'fail.html', '/fail/plain': 'fail-plain.html'})
        pages = [source for _, source, _ in shots.SHOTS if source.endswith('.html')]
        self.assertEqual(sorted(pages), sorted(kept.values()))

    def test_there_is_a_404(self):
        self.assertIn(404, [r[3] for r in self.requests('h1') + self.requests('h2')])


class ArgsTest(unittest.TestCase):
    def test_the_display_size(self):
        self.assertEqual(shots.parse_args([]).display, (800, 480))
        self.assertEqual(shots.parse_args(['--display', '640x400']).display, (640, 400))

    def test_a_bad_display_size_is_refused(self):
        for text in ('800', '63x480', '800x4097', 'axb'):
            with mock.patch('sys.stderr', io.StringIO()), self.assertRaises(SystemExit):
                shots.parse_args(['--display', text])

    def test_the_smallest_and_largest_sizes_are_taken(self):
        self.assertEqual(shots.parse_size('64x4096'), (64, 4096))


class CaptionsTest(unittest.TestCase):
    def test_each_picture_is_named_with_its_size_and_caption(self):
        text = shots.captions(shots.SHOTS, 'commit abc', (640, 480), 760, '2026-12-15',
                              {name: 1000 + i for i, (name, _, _) in enumerate(shots.SHOTS)})
        for i, (name, _, caption) in enumerate(shots.SHOTS):
            self.assertIn('- `%s` (%d bytes): %s\n' % (name, 1000 + i, caption), text)
        self.assertIn('on 2026-12-15, from hello_web on kvm-x86_64 built at commit abc: the '
                      'display at 640x480 under QEMU, the error pages in a headless browser '
                      '760 pixels wide.', text)
        self.assertTrue(text.startswith('# hello-web screenshots\n'))


class BuildNoteTest(unittest.TestCase):
    @staticmethod
    def git(head, status):
        def run(command, **_):
            out = head if 'rev-parse' in command else status
            return subprocess.CompletedProcess(command, 0, out, '')
        return run

    def test_a_clean_tree_is_its_commit(self):
        self.assertEqual(shots.build_note(self.git('abc123\n', '')), 'commit abc123')

    def test_changes_are_said(self):
        self.assertEqual(shots.build_note(self.git('abc123\n', ' M hello.cpp\n')),
                         'commit abc123 with uncommitted changes')

    def test_the_docs_themselves_do_not_count(self):
        seen = []
        shots.build_note(lambda command, **_: seen.append(command) or
                         subprocess.CompletedProcess(command, 0, '', ''))
        self.assertIn(':!examples/hello-web/docs', seen[1])


class RenderTest(unittest.TestCase):
    def test_the_page_is_cropped_to_its_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            asked = []

            def run(command, **_):
                asked.append(command)
                rgb = bytearray(b'\xff' * (60 * 3000 * 3))
                for x in range(10, 20):
                    rgb[(40 * 60 + x) * 3:(40 * 60 + x) * 3 + 3] = b'\x00\x00\x00'
                png.write_png(command[1], 60, 3000, bytes(rgb))
                return subprocess.CompletedProcess(command, 0, '', '')

            out = os.path.join(tmp, 'p.png')
            got = shots.render_page(lambda html, shot, w, h: ['browser', shot, html, w, h],
                                    '/x/page.html', out, 60, run=run)
            self.assertEqual(asked[0][2:], ['/x/page.html', 60, 3000])
            # Columns 10 to 19 and row 40, 12 around: from the left edge to column 31.
            self.assertEqual(got[:2], (32, 25))
            self.assertFalse(os.path.exists(out + '.browser.png'))

    def test_a_browser_that_fails_is_reported(self):
        def run(command, **_):
            return subprocess.CompletedProcess(command, 1, '', 'no display')
        with self.assertRaisesRegex(RuntimeError, 'did not render /x/p.html: no display'):
            shots.render_page(lambda *a: ['b'], '/x/p.html', '/nonexistent/o.png', 60, run=run)


class AnimationTest(unittest.TestCase):
    def test_each_frame_lasts_until_the_next_and_the_last_holds(self):
        self.assertEqual(shots.frame_delays([10.0, 10.25, 10.75], 11.0, 500, [1, 1, 1, 1]),
                         [25, 50, 25, 500])

    def test_each_frame_plays_at_its_own_speed(self):
        self.assertEqual(shots.frame_delays([10.0, 11.0, 11.5], 12.5, 250, [4, 2, 2, 2]),
                         [25, 25, 50, 250])

    def test_the_boot_plays_at_4x_and_the_traffic_at_2x(self):
        self.assertEqual((shots.BOOT_SPEED, shots.PLAYBACK_SPEED), (4, 2))
        # A frame taken at the traffic's start is the traffic's.
        self.assertEqual(shots.frame_speeds([1.0, 2.0, 3.0, 4.0], 3.0), [4, 4, 2, 2, 2])

    def test_no_frame_is_shorter_than_a_centisecond(self):
        self.assertEqual(shots.frame_delays([1.0, 1.001], 1.002, 300, [2, 2, 2]), [1, 1, 300])

    def test_a_wait_is_capped_in_the_run_s_time_at_its_speed(self):
        a, b = (1, 1, b'\x00\x00\x00'), (1, 1, b'\xff\x00\x00')
        # Boot frames (4x): a 3 s wait plays 1 s / 4; traffic frames (2x): 1 s / 2.
        _, frames = shots.animation_frames([a, a, a, a, b, b, b, b],
                                           [25] * 8, [4] * 4 + [2] * 4, 300)
        self.assertEqual([d for _, d in frames], [25, 300])
        _, frames = shots.animation_frames([a, a, a, b, b, b, a],
                                           [25] * 7, [4] * 3 + [2] * 4, 300)
        self.assertEqual([d for _, d in frames], [25, 50, 300])

    def test_the_last_frame_holds_even_when_the_screen_did_not_change(self):
        a, b = (1, 1, b'\x00\x00\x00'), (1, 1, b'\xff\x00\x00')
        _, frames = shots.animation_frames([a, b, b], [10, 10, 300], [2, 2, 2], 300)
        self.assertEqual([d for _, d in frames], [10, 300])

    def test_the_recorder_dumps_at_its_interval_until_stopped(self):
        dumped = []
        with tempfile.TemporaryDirectory() as tmp:
            recorder = shots.Recorder(dumped.append, tmp, 0.05)
            recorder.start()
            while len(dumped) < 3:
                time.sleep(0.01)
            recorder.stop()
            count = len(dumped)
            time.sleep(0.12)
            self.assertEqual(len(dumped), count)  # nothing after the stop
            self.assertEqual([p for _, p in recorder.frames], dumped)
            self.assertEqual(dumped[:3], [os.path.join(tmp, 'frame-%04d.ppm' % i)
                                          for i in range(3)])
            gaps = [b - a for (a, _), (b, _) in zip(recorder.frames, recorder.frames[1:])]
            self.assertTrue(all(0.04 < gap < 0.5 for gap in gaps), gaps)

    def test_a_failed_screendump_stops_the_recorder_and_is_reported(self):
        def dump(path):
            raise OSError('the monitor went away')
        recorder = shots.Recorder(dump, '/tmp', 0.01)
        recorder.start()
        recorder.join(5)
        self.assertFalse(recorder.is_alive())
        with self.assertRaisesRegex(RuntimeError, 'a screendump failed: the monitor went away'):
            recorder.stop()

    def run_of(self, tmp, pictures):
        paths = []
        for i, (width, height, rgb) in enumerate(pictures):
            paths.append(os.path.join(tmp, '%d.ppm' % i))
            Path(paths[-1]).write_bytes(b'P6\n%d %d\n255\n' % (width, height) + rgb)
        return {'frames': [(i * 0.25, p) for i, p in enumerate(paths[:-1])],
                'end': len(paths) * 0.25, 'last': paths[-1], 'traffic': 0.0}

    def test_the_animation_is_written_from_the_frames_and_the_last_picture(self):
        black, red = b'\x00\x00\x00' * 4, b'\xff\x00\x00' + b'\x00\x00\x00' * 3
        with tempfile.TemporaryDirectory() as tmp:
            run = self.run_of(tmp, [(2, 2, black), (2, 2, red)])
            target = os.path.join(tmp, 'a.gif')
            size = shots.write_animation(run, target, log=lambda s: None)
            data = Path(target).read_bytes()
        self.assertEqual(size, len(data))
        self.assertTrue(data.startswith(b'GIF89a'))
        # Two frames, the second the last picture, held LAST_FRAME_CS.
        self.assertEqual(data.count(b'\x21\xf9\x04'), 2)
        self.assertIn(b'\x21\xf9\x04\x04' + shots.LAST_FRAME_CS.to_bytes(2, 'little'), data)

    def test_an_animation_over_the_limit_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(shots, 'MAX_GIF_BYTES', 10):
            run = self.run_of(tmp, [(2, 2, b'\x00' * 12)] * 2)
            with self.assertRaisesRegex(RuntimeError, 'over 10: take frames less often'):
                shots.write_animation(run, os.path.join(tmp, 'a.gif'), log=lambda s: None)
            self.assertFalse(os.path.exists(os.path.join(tmp, 'a.gif')))


class MainTest(unittest.TestCase):
    def test_no_optimizer_refuses_before_anything_runs(self):
        # --out a temporary directory: a mutant that drops the refusal writes the captions
        # there, not over the checkout's docs/README.md.
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(png, 'find_optimizer', return_value=None), \
                mock.patch.object(shots, 'take') as take, \
                mock.patch.object(subprocess, 'run') as run:
            with self.assertRaisesRegex(SystemExit, 'no PNG optimizer'):
                shots.main(['--no-build', '--out', tmp])
        take.assert_not_called()
        run.assert_not_called()

    def test_the_captions_are_written_beside_the_pictures(self):
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(png, 'find_optimizer', return_value=('oxipng', 'x')), \
                mock.patch.object(shots, 'build_note', return_value='commit c'), \
                mock.patch.dict(os.environ, {}, clear=False), \
                mock.patch.object(shots, 'take',
                                  return_value={n: 5 for n, _, _ in shots.SHOTS}), \
                mock.patch('sys.stdout', io.StringIO()):
            os.environ.pop('VTR_SHOTS_BUILD', None)
            shots.main(['--no-build', '--out', tmp])
            text = Path(tmp, 'README.md').read_text()
        self.assertIn('built at commit c:', text)
        self.assertIn('- `event-log.png` (5 bytes)', text)


if __name__ == '__main__':
    unittest.main()
