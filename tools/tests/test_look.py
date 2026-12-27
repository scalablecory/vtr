"""tools/browser/look.py, which takes pictures of a site's pages: what a picture asks for, and
what is said when there is none, with a visitor that stands in for the browser. Mutations:
look_mutations.json."""
import contextlib
import importlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import urllib.error
import urllib.request

_DIR = Path(__file__).resolve().parents[1] / 'browser'
with mock.patch.object(sys, 'path', [str(_DIR), *sys.path]):
    look = importlib.import_module('look')


def get(url):
    try:
        with urllib.request.urlopen(url, timeout=10) as answer:
            return answer.read().decode()
    except urllib.error.HTTPError as error:
        with error:
            return error.code


class PictureTest(unittest.TestCase):
    def test_a_name_a_path_and_a_size_are_enough(self):
        self.assertEqual(look.picture('a vtr/?x=1#y 390x844'), {
            'name': 'a', 'path': '/vtr/?x=1#y', 'size': (390, 844), 'looks': ['light'],
            'runner': False, 'at': '', 'clicks': [], 'wait': 1.0})

    def test_the_words_after_them(self):
        got = look.picture('a / 1x1 bars dark click=#b click=.c[d="e"] at=h2 wait=2.5')
        self.assertEqual((got['looks'], got['clicks'], got['at'], got['wait']),
                         (['dark', 'bars'], ['#b', '.c[d="e"]'], 'h2', 2.5))
        self.assertIn('"runner": true', look.frame(look.picture('a / 1x1 runner')))

    def test_what_is_no_picture_is_refused(self):
        for text in ('a /', 'a / 390', 'a / x844', 'a/b / 1x1', 'a / 0x1', 'a / 1x1 drak',
                     'a / 1x1 at=', 'a / 1x1 wait=long'):
            with self.assertRaises(look.Bad, msg=text):
                look.picture(text)

    def test_the_frame_has_the_size_and_cannot_be_ended_by_a_word(self):
        text = look.frame(look.picture('a /?a=1&b="2 390x844 at=</script>'))
        self.assertIn('width="390" height="844" src="/?a=1&amp;b=&quot;2"', text)
        self.assertEqual(text.count('</script>'), 1)


class TakeTest(unittest.TestCase):
    def setUp(self):
        holder = tempfile.TemporaryDirectory()
        self.addCleanup(holder.cleanup)
        self.dir = Path(holder.name)
        (self.dir / 'site/sub').mkdir(parents=True)
        (self.dir / 'site/sub/index.html').write_text('the page', encoding='utf-8')
        self.shot = self.dir / 'out/a.png'
        self.shot.parent.mkdir()

    def take(self, text='a sub/ 390x844 dark', passed=True, draws=True, asks=(), late=0):
        self.visits = []

        def visit(found, url, seconds, shot, size, looks):
            self.visits.append((found, size, looks, os.path.exists(shot)))
            if len(self.visits) <= late:
                return
            site = url.removesuffix('/_test/frame')
            self.frame = get(url)
            self.got = [get(site + path) for path in asks]
            body = json.dumps({'passed': passed, 'text': 'nothing is #b'}).encode()
            urllib.request.urlopen(site + '/_test/report', body, timeout=10).close()
            if draws:
                Path(shot).write_text('new', encoding='utf-8')
        return look.take(self.dir / 'site', self.shot.parent, look.picture(text), 'x', visit)

    def test_a_picture_is_made_as_asked(self):
        (self.dir / 'site/index.html').write_text('the first', encoding='utf-8')
        self.assertEqual(self.take(asks=['/sub/', '/']), [])
        self.assertEqual(self.got, ['the page', 'the first'])
        self.assertIn('src="/sub/"', self.frame)
        self.assertEqual(self.visits, [('x', (500, 844), ['dark'], False)])
        self.take('a sub/ 1200x700')
        self.assertEqual(self.visits[0][1], (1200, 700))

    def test_an_old_picture_is_never_taken_for_the_new_one(self):
        self.shot.write_text('old', encoding='utf-8')
        self.assertEqual(self.take(draws=False), ['no picture'])
        self.assertFalse(self.shot.exists())

    def test_what_the_page_did_not_find_is_said(self):
        self.assertEqual(self.take(passed=False, asks=['/none.js']),
                         ['not found: /none.js', 'nothing is #b'])

    def test_a_browser_that_did_not_find_the_server_tries_again(self):
        self.assertEqual(self.take(late=2), [])
        self.assertEqual(len(self.visits), 3)

    def main(self, *pictures, wrong=(), found='x', more=()):
        out = io.StringIO()
        with mock.patch.object(look.browser, 'find', lambda: found), \
                mock.patch.object(look, 'take', side_effect=[list(each) for each in wrong]), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            status = look.main(['--site', str(self.dir / 'site'), '--out', str(self.dir / 'o'),
                                *more, *pictures])
        return status, out.getvalue()

    def test_the_status_says_whether_all_were_made(self):
        self.assertEqual(self.main('a / 1x1', wrong=[[]])[0], 0)
        status, says = self.main('a / 1x1', 'b / 1x1', wrong=[['no picture'], []])
        self.assertEqual(status, 1)
        self.assertRegex(says, r'o/a\.png\n  no picture\n.*o/b\.png\n$')
        self.assertEqual(self.main('a / 1x1', found=None)[0], 77)

    def test_the_site_is_built_first_and_its_folder_replaced(self):
        built = self.dir / 'built'
        built.mkdir()
        (built / 'new.html').write_text('new', encoding='utf-8')
        more = ['--build', 'wasm:website', '--from', str(built)]
        with mock.patch.object(look.subprocess, 'run') as run:
            run.return_value.returncode = 1
            self.assertEqual(self.main('a / 1x1', more=more)[0], 1)
            self.assertTrue((self.dir / 'site/sub').exists())
            run.return_value.returncode = 0
            self.assertEqual(self.main('a / 1x1', wrong=[[]], more=more)[0], 0)
        self.assertEqual(run.call_args.args[0][2:], ['build', '-p', 'wasm', 'website'])
        self.assertEqual(os.listdir(self.dir / 'site'), ['new.html'])


if __name__ == '__main__':
    unittest.main()
