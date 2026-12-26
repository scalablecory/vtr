"""tools/screenshots/error_pages.py: which pages it takes, what it accepts as the image's answer,
the crop, the captions, and what it does without an optimizer or a browser; on fixtures (no QEMU
and no browser). Mutations: tools/tests/error_pages_mutations.json."""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'screenshots'))
import error_pages  # noqa: E402

png = error_pages.shots.png
FAIL, PLAIN = 'error-page-fail.png', 'error-page-fail-plain.png'
RECORD = ('# hello-web screenshots\n\nTaken on a live network.\n\n'
          '- `event-log.png` (13 bytes): The last frame.\n'
          '- `%s` (1 bytes): Old words.\n- `%s` (2 bytes): Old words.\n\nMore.\n' % (FAIL, PLAIN))


def shown(width, height, ink):
    """A white picture WIDTH by HEIGHT with one black pixel at each place of INK."""
    rgb = bytearray(b'\xff' * (width * height * 3))
    for x, y in ink:
        rgb[(y * width + x) * 3:(y * width + x) * 3 + 3] = b'\0\0\0'
    return width, height, bytes(rgb)


class PagesTest(unittest.TestCase):
    def test_the_two_pictures_are_of_the_two_failing_routes(self):
        self.assertEqual(error_pages.pages(), [(FAIL, 'fail.html', '/fail'),
                                               (PLAIN, 'fail-plain.html', '/fail/plain')])

    def answer(self, said):
        calls = []

        def run(command, **_):
            calls.append(command)
            return SimpleNamespace(stdout=said, stderr='')
        error_pages.save_answer('192.0.2.1', '/fail', '/a/fail.html', run)
        return calls[0]

    def test_the_page_is_asked_for_as_html(self):
        command = self.answer('500 text/html; charset=utf-8')
        self.assertIn('Accept: text/html', command)
        self.assertEqual(command[-1], 'http://192.0.2.1/fail')

    def test_an_answer_that_is_not_the_page_is_refused(self):
        for said in ('200 text/html; charset=utf-8', '500 text/plain; charset=utf-8', '000 '):
            with self.assertRaisesRegex(RuntimeError, '/fail'):
                self.answer(said)


class PrivateTest(unittest.TestCase):
    def test_what_a_published_page_must_not_hold_is_found(self):
        for text in ('/home/somebody/vtr/hello.cpp:87', '/Users/somebody/x', r'C:\src\hello.cpp',
                     '/root/vtr', '10.0.2.15', 'fe80::1', '2001:db8::7', '52:54:00:12:34:56'):
            self.assertEqual(error_pages.private('<p>at %s</p>' % text, []), [text])
        self.assertEqual(error_pages.private('on Box-7, by me', ['box-7', 'me', '']),
                         ['Box-7', 'me'])

    def test_what_the_page_says_of_the_program_is_not(self):
        text = ('vtr::raise&lt;vtr::state_conflict&gt; at web::add::be web::be hello.cpp:87 '
                'std::byte libraries/net/web/x.hpp:1041:12 GET /fail 500 1.2.3 12:30 some name-7')
        self.assertEqual(error_pages.private(text, ['me', 'name']), [])

    def test_a_page_is_kept_byte_for_byte_or_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder, 'fail.html')
            path.write_bytes(b'<p>a\r\n\xc3\xa9</p>')
            self.assertEqual(error_pages.kept_page(path), b'<p>a\r\n\xc3\xa9</p>')
            for name in (error_pages.socket.gethostname(), error_pages.getpass.getuser()):
                path.write_text('at ' + name, encoding='utf-8')
                with self.assertRaisesRegex(RuntimeError, 'not to be published'):
                    error_pages.kept_page(path)


class ShowTest(unittest.TestCase):
    def test_a_picture_is_cropped_to_what_the_page_shows(self):
        def take(_, out, want, _found):
            self.assertEqual(want['size'], (100, error_pages.TALLEST))
            self.assertEqual(want['looks'], ['light'])
            # The window is wider than the page: what is right of it is not the page's.
            png.write_png(os.path.join(out, 'page.png'),
                          *shown(150, 90, [(20, 20), (59, 49), (140, 80)]))
            return []
        with tempfile.TemporaryDirectory() as folder:
            width, height, _ = error_pages.show(folder, 'fail.html', 100, 'edge', take)
        self.assertEqual((width, height), (40 + 24, 30 + 24))

    def test_a_page_that_did_not_show_is_an_error(self):
        with tempfile.TemporaryDirectory() as folder, \
                self.assertRaisesRegex(RuntimeError, 'fail.html: no picture'):
            error_pages.show(folder, 'fail.html', 100, 'edge', lambda *_: ['no picture'])


class CaptionsTest(unittest.TestCase):
    def test_only_the_two_captions_change_and_the_note_is_last(self):
        text = error_pages.recaption(RECORD, {FAIL: 70, PLAIN: 80}, error_pages.RETAKEN + ' now.')
        self.assertIn('Taken on a live network.\n', text)
        self.assertIn('- `event-log.png` (13 bytes): The last frame.\n', text)
        self.assertIn('\n- `%s` (70 bytes): GET /fail with' % FAIL, text)
        self.assertIn('\n- `%s` (80 bytes): GET /fail/plain: an exception' % PLAIN, text)
        self.assertNotIn('Old words', text)
        self.assertTrue(text.endswith('\nMore.\n\n%s now.\n' % error_pages.RETAKEN))

    def test_a_second_note_takes_the_place_of_the_first(self):
        once = error_pages.recaption(RECORD, {FAIL: 7}, error_pages.RETAKEN + ' first.')
        self.assertEqual(error_pages.recaption(once, {FAIL: 7}, error_pages.RETAKEN + ' first.'),
                         once)

    def test_a_record_without_the_caption_is_an_error(self):
        with self.assertRaisesRegex(RuntimeError, '0 captions of ' + FAIL):
            error_pages.recaption('# nothing\n', {FAIL: 7}, 'n')


class MainTest(unittest.TestCase):
    def run_main(self, optimizer=('oxipng', '/bin/oxipng'), found='edge', wrong=False,
                 page=b'the page'):
        """main() with a stand-in for the image, which answers PAGE, the browser and the
        optimizer, which makes every picture 5 bytes: (status, folder's files)."""
        def fetch(command, **_):
            for _, kept, _ in error_pages.pages():
                Path(command[command.index('--fetch') + 1], kept).write_bytes(page + kept.encode())

        def optimize(path, tool, **_):
            self.assertEqual(tool, optimizer)
            Path(path).write_bytes(b'small')
            return 99, 5

        def show(_folder, kept, _width, _found):
            if wrong and kept == 'fail-plain.html':
                raise RuntimeError('no picture')
            return shown(30, 20, [(1, 1)])
        with tempfile.TemporaryDirectory() as out, \
                mock.patch.object(png, 'find_optimizer', return_value=optimizer), \
                mock.patch.object(png, 'optimize', optimize), \
                mock.patch.object(error_pages.browser, 'find', return_value=found), \
                mock.patch.object(error_pages.shots, 'build_note', return_value='commit c'), \
                mock.patch.object(error_pages, 'show', show), \
                mock.patch.object(error_pages.subprocess, 'run', fetch), \
                contextlib.redirect_stdout(io.StringIO()), \
                contextlib.redirect_stderr(io.StringIO()):
            Path(out, 'README.md').write_text(RECORD, encoding='utf-8')
            try:
                status = error_pages.main(['--no-build', '--out', out])
            except RuntimeError:
                status = 'raised'
            return status, {p.name: p.read_bytes() for p in Path(out).iterdir()}

    def test_without_an_optimizer_it_refuses(self):
        status, files = self.run_main(optimizer=None)
        self.assertEqual((status, files), (1, {'README.md': RECORD.encode()}))

    def test_both_are_optimized_and_captioned_with_their_sizes(self):
        status, files = self.run_main()
        self.assertEqual(status, 0)
        record = files.pop('README.md').decode()
        self.assertEqual(files, {FAIL: b'small', PLAIN: b'small',
                                 'error-page-fail.html': b'the pagefail.html'})
        self.assertIn('`%s` (5 bytes)' % FAIL, record)
        self.assertIn('`%s` (5 bytes)' % PLAIN, record)
        self.assertIn('built at commit c and booted', record)

    def test_without_a_browser_it_is_a_skip(self):
        self.assertEqual(self.run_main(found=None)[0], 77)

    def test_a_page_that_fails_leaves_every_file_as_it_was(self):
        for wrong in ({'wrong': True}, {'page': b'/home/somebody/'}):
            status, files = self.run_main(**wrong)
            self.assertEqual((status, files), ('raised', {'README.md': RECORD.encode()}))


if __name__ == '__main__':
    unittest.main()
