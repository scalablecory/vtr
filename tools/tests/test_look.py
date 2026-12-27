"""tools/browser/look.py, which takes pictures of a site's pages: what a picture asks for, and
what is said when there is none, with a visitor that stands in for the browser. Mutations:
look_mutations.json."""
import contextlib
import importlib
import io
import json
import os
from pathlib import Path
import socket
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
                         (['dark', 'bars'], [('#b', None), ('.c[d="e"]', None)], 'h2', 2.5))
        got = look.picture('a / 1x1 type=[d="e"]=two%20words click=#b type=#c=')
        self.assertEqual(got['clicks'], [('[d="e"]', 'two words'), ('#b', None), ('#c', '')])
        self.assertIn('"runner": true', look.frame(look.picture('a / 1x1 runner')))

    def test_what_is_no_picture_is_refused(self):
        for text in ('a /', 'a / 390', 'a / x844', 'a/b / 1x1', 'a / 0x1', 'a / 1x1 drak',
                     'a / 1x1 at=', 'a / 1x1 wait=long', 'a / 1x1 type=#b',
                     'a / 1x1 script=/no/such.js'):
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

    def test_a_file_that_was_lost_is_said_once_and_one_that_is_not_there_by_the_server(self):
        site = look.Site(self.dir, look.picture('a / 1x1'))
        self.addCleanup(site.server_close)
        site.missing = ['/a b.js']
        self.assertEqual(site.new('/a%20b.js did not arrive (404)\n/b.css did not arrive '
                                  '(no answer)'), ['/b.css did not arrive (no answer)'])

    @unittest.skipUnless(look.browser.find(), 'no headless browser on this machine')
    def test_a_script_runs_in_the_page_and_a_lost_file_is_named_in_a_browser(self):
        (self.dir / 'site/a.html').write_text(
            '<!DOCTYPE html><meta http-equiv="Content-Security-Policy" content="script-src '
            "'self'\"><link rel=\"stylesheet\" href=\"lost.css\"><p id=\"b\">", encoding='utf-8')
        (self.dir / 'good.js').write_text(
            'await null; if (location.pathname !== "/a.html") throw Error(location);\n'
            'document.querySelector("#b").id = "made"; // the last line', encoding='utf-8')
        (self.dir / 'bad.js').write_text('nosuch()', encoding='utf-8')
        answers = look.run_page.Request.do_GET

        def loses(request):
            if request.path != '/lost.css':
                answers(request)
                return
            request.close_connection = True
            request.connection.shutdown(socket.SHUT_RDWR)
        lost = '/lost.css did not arrive (no answer)'
        with mock.patch.object(look.run_page.Request, 'do_GET', loses):
            for name, wrong in (('good', lost),
                                ('bad', 'the script put into the page: ReferenceError: nosuch is '
                                        'not defined')):
                want = look.picture('a a.html 390x300 wait=0 script=%s click=#made' % (
                    self.dir / (name + '.js')))
                self.assertEqual(look.take(self.dir / 'site', self.shot.parent, want,
                                           look.browser.find()), [wrong])

    @unittest.skipUnless(look.browser.find(), 'no headless browser on this machine')
    def test_a_report_that_was_lost_is_sent_again_in_a_browser(self):
        takes, left = look.run_page.Request.do_POST, [0]

        def loses(request):
            if left[0] == 0:
                takes(request)
                return
            left[0] -= 1
            request.close_connection = True
            request.connection.shutdown(socket.SHUT_RDWR)
        with mock.patch.object(look.run_page.Request, 'do_POST', loses):
            for click, wrong in (('', []), (' click=#none', ['nothing is #none'])):
                left[0] = 2
                want = look.picture('a sub/ 390x300 wait=0' + click)
                self.assertEqual(look.take(self.dir / 'site', self.shot.parent, want,
                                           look.browser.find()), wrong)
                self.assertEqual(left, [0])

    def test_a_picture_without_a_report_is_told(self):
        def visit(found, url, seconds, shot, size, looks):
            get(url)
            Path(shot).write_text('new', encoding='utf-8')
        self.assertEqual(look.take(self.dir / 'site', self.shot.parent,
                                   look.picture('a sub/ 390x300'), 'x', visit),
                         ['no report from the page: the picture may show it half done'])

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

    def test_a_sheet_has_the_pictures_beside_each_other_and_the_old_ones_above(self):
        for folder, names in (('new', 'ab'), ('old', 'a')):
            (self.dir / folder).mkdir()
            for name in names:
                (self.dir / folder / (name + '.png')).write_text(folder + name, encoding='utf-8')
        wanted = [look.picture('a / 400x300'), look.picture('b / 100x800')]

        def visit(_found, url, _seconds, shot, size, looks):
            site, _ = url.removesuffix('/_test/frame'), get(url)
            self.size, self.page = size, get(site + '/')
            self.got = [get('%s/%s.png' % (site, n)) for n in self.asks]
            urllib.request.urlopen(site + '/_test/report', b'{"passed": true, "text": ""}',
                                   timeout=10).close()
            Path(shot).write_text('sheet', encoding='utf-8')
        path, self.asks = self.dir / 'out/all.png', ['before/a', 'after/a', 'after/b']
        self.assertEqual(look.sheet(path, wanted, self.dir / 'new', self.dir / 'old', 0.5, 'x',
                                    visit), [])
        self.assertEqual((path.read_text(encoding='utf-8'), self.got),
                         ('sheet', ['olda', 'newa', 'newb']))
        # 200 and 50 wide with 12 between; two rows of a label's 24 and 400, with 12 between.
        self.assertEqual(look.layout(wanted, [('', 'x')] * 2, 0.5)[1:], (262, 860))
        self.assertEqual(self.size, (500, 860))
        self.assertIn('left:212px;top:436px;width:50px">b after</p>', self.page)
        self.assertIn('left:212px;top:460px;width:50px;height:400px"><img src="after/b.png" '
                      'alt="none" style="transform:scale(0.5)">', self.page)
        self.asks = ['now/a', 'now/b']
        self.assertEqual(look.sheet(path, wanted, self.dir / 'new', None, 0.5, 'x', visit), [])
        self.assertEqual((self.size, self.got), ((500, 424), ['newa', 'newb']))

    def test_a_sheet_is_asked_for_and_can_fail(self):
        at = str(self.dir / 'all.png')
        with mock.patch.object(look, 'sheet', return_value=[]) as made:
            self.main('a / 1x1', wrong=[[]])
            made.assert_not_called()
            status, says = self.main('a / 1x1', wrong=[[]], more=[
                '--sheet', at, '--before', 'old', '--scale', '0.25'])
            self.assertEqual(status, 0)
            self.assertTrue(says.endswith(at + '\n'))
            self.assertEqual(made.call_args.args[3:5], (Path('old'), 0.25))
            made.return_value = ['no picture']
            status, says = self.main('a / 1x1', wrong=[[]], more=['--sheet', at])
            self.assertEqual(status, 1)
            self.assertTrue(says.endswith(at + '\n  no picture\n'))

    def test_each_picture_in_both_letters_beside_each_other(self):
        with mock.patch.object(look, 'sheet', return_value=[]) as sheet:
            status, says = self.main('a / 1x1 dark', 'b / 1x1 runner', wrong=[[]] * 3, more=[
                '--both-letters', '--sheet', str(self.dir / 's.png')])
        self.assertEqual((status, [Path(line).stem for line in says.splitlines()]),
                         (0, ['a', 'a-runner', 'b', 's']))
        self.assertEqual([(want['name'], want['runner'], want['looks'])
                          for want in sheet.call_args.args[1]],
                         [('a', False, ['dark']), ('a-runner', True, ['dark']),
                          ('b', True, ['light'])])

    def test_two_pictures_of_one_name_are_refused(self):
        for more, pictures in (([], ['a / 1x1', 'a / 2x2']),
                               (['--both-letters'], ['a / 1x1', 'a-runner / 1x1'])):
            with self.assertRaises(SystemExit), \
                    mock.patch.object(look.argparse.ArgumentParser, 'error',
                                      side_effect=SystemExit) as error:
                self.main(*pictures, wrong=[[]] * 3, more=more)
            self.assertIn('two pictures of one name', error.call_args.args[0])

    def test_what_is_no_sheet_is_refused_before_a_picture_is_made(self):
        for more in (['--before', 'old'], ['--sheet', 'all.jpg'], ['--sheet', 'a b.png'],
                     ['--sheet', 'all.png', '--scale', '0'],
                     ['--sheet', str(self.dir / 'o/a.png')]):
            with self.assertRaises(SystemExit) as stop:
                self.main('a / 1x1', more=more)
            self.assertEqual(stop.exception.code, 2, more)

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
