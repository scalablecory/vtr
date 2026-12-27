"""tools/browser/words.py and words.js, which look for words of a page that cannot be read: what a
page's faults become, and, in a real browser, pages with a fault planted beside the same without.
Mutations: words_mutations.json."""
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
import urllib.request

_DIR = Path(__file__).resolve().parents[1] / 'browser'
with mock.patch.object(sys, 'path', [str(_DIR), *sys.path]):
    words = importlib.import_module('words')


class Folder(unittest.TestCase):
    def setUp(self):
        holder = tempfile.TemporaryDirectory()
        self.addCleanup(holder.cleanup)
        self.dir = Path(holder.name)

    def page(self, path, body, style=''):
        (self.dir / path).parent.mkdir(parents=True, exist_ok=True)
        (self.dir / path).write_text(
            '<!DOCTYPE html><style>body{margin:0;font:16px/20px sans-serif}p{margin:0}%s</style>%s'
            % (style, body), encoding='utf-8')

    def main(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            status = words.main(['--site', str(self.dir), *args])
        return status, out.getvalue().splitlines()


class ToldTest(Folder):
    def test_a_fault_is_told_once_with_the_widths_that_have_it(self):
        both = ['system', 'runner']
        self.assertEqual(words.told([['system', 390, 'a'], ['system', 320, 'a'],
                                     ['runner', 390, 'a'], ['runner', 320, 'a']],
                                    [700, 390, 320], both), ['390 320: a'])
        self.assertEqual(words.told([['system', 700, 'a'], ['system', 320, 'a'],
                                     ['runner', 320, 'a'], ['runner', 320, 'b']],
                                    [700, 320], both),
                         ['every width, letters of the system: a', '320, letters of the runner: a',
                          '320, letters of the runner: b'])
        self.assertEqual(words.told([['runner', 320, 'a']], [700, 320], ['runner']), ['320: a'])

    def test_the_pages_of_a_folder_have_their_addresses(self):
        for path in ('index.html', 'b/index.html', 'b/myindex.html', 'c.txt'):
            self.page(path, '')
        self.assertEqual(words.pages(self.dir), ['/b/', '/b/myindex.html', '/'])

    def looked(self, report=None, asks=()):
        def visit(_found, url, _seconds):
            with urllib.request.urlopen(url, timeout=10) as answer:
                self.frame = answer.read().decode()
            site = url.removesuffix('/_test/frame')
            for path in asks:
                with contextlib.suppress(urllib.error.HTTPError):
                    urllib.request.urlopen(site + path, timeout=10).close()
            if report:
                urllib.request.urlopen(site + '/_test/report', json.dumps(report).encode(),
                                       timeout=10).close()
        return words.look_at(self.dir, 'a.html?x="', [320], ['runner'], 'x', visit)

    def test_a_page_that_was_not_looked_at_is_a_fault(self):
        self.assertEqual(self.looked(), (['the page did not answer'], None))
        self.assertIn('src="/a.html?x=&quot;"', self.frame)
        self.assertEqual(self.looked({'passed': False, 'text': 'why'}, ['/no.css']),
                         (['not found: /no.css', 'why'], None))
        empty = {'looked': 0, 'faults': [], 'lost': []}
        self.assertEqual(self.looked({'passed': True, 'text': json.dumps(empty)}),
                         (['no words are on it'], None))

    def test_a_page_that_lost_a_file_is_looked_at_and_has_a_fault(self):
        said = {'looked': 3, 'faults': [['runner', 320, 'a']], 'lost': [
            '/no.css did not arrive (404)', '/x.css did not arrive (no answer)']}
        self.assertEqual(
            self.looked({'passed': True, 'text': json.dumps(said)}, ['/no.css', '/no.css']),
            (['not found: /no.css', '/x.css did not arrive (no answer)', 'every width: a'], 3))

    def test_the_end_counts_the_pages_and_the_status_has_the_faults(self):
        self.page('a.html', 'a')
        for wrong, looked, status, end in (
                ([], 7, 0, '1 of 1 page(s) looked at, 7 text(s), 6 wide, in this system\'s '
                           "letters and the runner's: 0 with a fault"),
                (['x'], None, 1, '0 of 1 page(s) looked at, 0 text(s), 6 wide, in this '
                                 "system's letters and the runner's: 1 with a fault")):
            with mock.patch.object(words.browser, 'find', lambda: 'x'), \
                    mock.patch.object(words, 'look_at', return_value=(wrong, looked)):
                self.assertEqual(self.main(), (
                    status, ['/a.html  ' + line for line in wrong] + ['words: ' + end]))

    def test_without_a_browser_it_is_a_skip_and_without_a_page_an_error(self):
        with mock.patch.object(words.browser, 'find', lambda: None):
            with self.assertRaises(SystemExit):
                self.main()
            self.page('a.html', 'a')
            self.assertEqual(self.main()[0], 77)
            for more in (['--widths', '320,x'], ['--widths', '0'], ['-j', '0']):
                with self.assertRaises(SystemExit):
                    self.main(*more)


# {what: (the fault that is told or None, its style, its body)}: each fault beside the nearest
# that is none.
CASES = {
    'a box hides the end': (
        'cut off: "a long word" by #b', '#b{width:40px;overflow:hidden;white-space:nowrap}',
        '<p id="b">a long word'),
    'a box that can be scrolled': (
        None, '#b{width:40px;overflow:auto;white-space:nowrap}', '<p id="b">a long word'),
    'a box that says that there is more': (
        None, '#b{width:40px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis}',
        '<p id="b">a long word'),
    'a box hides the last line': (
        'cut off: "one two three" by #b', '#b{width:50px;height:30px;overflow:hidden}',
        '<p id="b">one two three'),
    'a box hides only the room below the letters': (
        None, '#b{height:16px;overflow:hidden}', '<p id="b">one'),
    'a box hides what is all beyond it': (
        None, '#b{height:20px;overflow:hidden}', '<div id="b"><p>one<p>two</div>'),
    'words for a screen reader': (
        None, '#b{position:absolute;width:1px;height:1px;overflow:hidden;line-height:normal;'
              'white-space:nowrap}',
        '<p>seen<p id="b">for a reader'),
    'what is placed from outside of the box': (
        None, '#b{width:40px;height:20px;overflow:hidden}i{position:absolute;white-space:nowrap}',
        '<p id="b"><i>a long word</i>'),
    'what is placed from the box itself': (
        'cut off: "a long word" by #b',
        '#b{width:40px;height:20px;overflow:hidden;position:relative}'
        'i{position:absolute;white-space:nowrap}', '<p id="b"><i>a long word</i>'),
    'a picture hides the end': (
        'cut off: "a long word" by #b', '',
        '<svg id="b" width="40" height="20"><text x="0" y="15">a long word</text></svg>'),
    'a button that is too narrow': (
        'beyond their box: "a long word" in #b', '#b{width:40px;border:1px solid;'
        'white-space:nowrap}', '<p id="b">a long word'),
    'a button as wide as its words': (
        None, '#b{display:inline-block;border:1px solid}', '<p id="b">a long word'),
    'beyond the window': (
        'beyond the window: "a long word" in #b', '#b{margin-left:280px;white-space:nowrap}',
        '<p id="b">a long word'),
    'beyond the window all of it': (
        'beyond the window: "a long word" in #b', '#b{margin-left:400px;white-space:nowrap}',
        '<p id="b">a long word'),
    'a menu that waits outside of the window': (
        None, 'body{overflow-x:hidden}#b{position:absolute;left:400px}', '<p>one<p id="b">two'),
    'two words in one place': (
        'on each other: "one" and "two"', '#b{margin-top:-15px}', '<p>one<p id="b">two'),
    'two lines close to each other': (
        None, '#b{margin-top:-4px}', '<p>one<p id="b">two'),
    'a dialog over the page': (
        None, '#b{position:absolute;top:0;background:white}', '<p>one<p id="b">two'),
    'words over a page without a ground of their own': (
        'on each other: "one" and "two"', '#b{position:absolute;top:0}', '<p>one<p id="b">two'),
    'words that a scrolled box has beyond its end': (
        None, '#b{height:20px;overflow:auto}', '<div id="b"><p>one<p>two</div><p>three'),
    'words that are not shown': (
        None, '#b{margin-top:-20px;visibility:hidden}', '<p>one<p id="b">two'),
    'words in a fold': (
        'cut off: "a long word" by #b', '#b{width:40px;overflow:hidden;white-space:nowrap}',
        '<details><summary>more</summary><p id="b">a long word</details>'),
}


@unittest.skipUnless(words.browser.find(), 'no headless browser on this machine')
class PagesTest(Folder):
    def test_each_fault_is_told_and_what_is_like_it_is_not(self):
        frames = []
        for i, (_, style, body) in enumerate(CASES.values()):
            self.page('%02d.html' % i, body.replace('<details>', '<details open>'), style)
            frames.append('<iframe src="%02d.html" width="320" height="200"></iframe>' % i)
        (self.dir / 'all.html').write_text(
            '<!DOCTYPE html>%s<script type="module">import { report } from "/_test/page.js";'
            'import { words } from "/_test/words.js";'
            'if (document.readyState !== "complete") await new Promise((on) => { onload = on; });'
            'await report(true, JSON.stringify(Array.from(frames).map((one) => [...words(one)])));'
            '</script>' % ''.join(frames), encoding='utf-8')
        report, missing = words.run_page.run(
            [('/', str(self.dir))], 'all.html', 20, lambda url, seconds, tools: words.browser.visit(
                words.browser.find(), url, seconds, tools=tools))
        self.assertEqual((report['passed'], missing), (True, []), report)
        told = dict(zip(CASES, json.loads(report['text'])))
        for what, (fault, _, _) in CASES.items():
            with self.subTest(what):
                self.assertEqual(told[what], [fault] if fault else [])

    def test_the_runners_wider_letters_and_each_width_are_looked_at(self):
        if not os.path.isfile(words.run_page.FONTS + '/DejaVuSans.ttf'):
            self.skipTest('no DejaVu Sans on this machine')
        # 20 letters: 11.0 to a letter in DejaVu Sans's bold, less in Arial.
        self.page('a.html', '<p id="b">nnnnnnnnnnnnnnnnnnnn',
                  '#b{font:16px system-ui;width:50%;overflow:hidden}')
        status, lines = self.main('--widths', '900,380')
        cut = ': cut off: "nnnnnnnnnnnnnnnnnnnn" by #b'
        self.assertEqual((status, len(lines[:-1])), (1, 1))
        # A machine whose own letters are as wide has the fault without the runner's.
        self.assertIn(lines[0], ('/a.html  380, letters of the runner' + cut,
                                 '/a.html  380' + cut))


if __name__ == '__main__':
    unittest.main()
