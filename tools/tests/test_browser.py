"""tools/browser/: the server of a test page and what is made of its report (run_page.py), with
a visitor that asks as a browser does; and how a browser is found, started and ended
(browser.py), with scripts that stand in for one. Mutations: browser_mutations.json."""
import contextlib
import http.client
import importlib
import io
import json
import os
from pathlib import Path
import socket
import stat
import sys
import tempfile
import threading
import unittest
from unittest import mock
import urllib.error
import urllib.request

_DIR = Path(__file__).resolve().parents[1] / 'browser'
with mock.patch.object(sys, 'path', [str(_DIR), *sys.path]):
    browser = importlib.import_module('browser')
    run_page = importlib.import_module('run_page')


def get(url):
    """(status, type, text) of a GET."""
    try:
        with urllib.request.urlopen(url, timeout=10) as answer:
            return answer.status, answer.headers['Content-Type'], answer.read().decode()
    except urllib.error.HTTPError as e:
        with e:
            return e.code, e.headers['Content-Type'], ''


def post(url, value):
    body = value if isinstance(value, bytes) else json.dumps(value).encode()
    with contextlib.suppress(urllib.error.HTTPError):
        urllib.request.urlopen(url, body, timeout=10).close()


class Tree(unittest.TestCase):
    """A folder with files, deleted after the test."""

    def setUp(self):
        holder = tempfile.TemporaryDirectory()
        self.addCleanup(holder.cleanup)
        self.dir = os.path.realpath(holder.name)

    def file(self, name, text='', mode=0o644):
        path = os.path.join(self.dir, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        Path(path).write_text(text, encoding='utf-8')
        os.chmod(path, mode)
        return path


class ServerTest(Tree):
    def run_with(self, visit, mounts=None, **more):
        """run() with a visitor that is given the server's address."""
        self.visits = 0

        def visitor(url, _seconds, tools):
            self.visits += 1
            self.tools = tools
            visit(url.removesuffix('/_test/frame'))
        return run_page.run(mounts or [('/', self.dir)], 'a.html', 5, visitor, **more)

    def seen(self, paths, mounts=None):
        """What a visitor gets for each of the paths, and those that were missing."""
        got = []

        def visit(site):
            get(site + '/_test/frame')
            got.extend(get(site + path) for path in paths)
            post(site + '/_test/report', {'passed': True, 'text': ''})
        return got, self.run_with(visit, mounts)[1]

    def test_the_page_is_in_a_frame_and_its_report_is_the_result(self):
        self.file('a.html', '<p>')

        def visit(site):
            self.assertIn('<iframe src="/a.html">', get(site + '/_test/frame')[2])
            post(site + '/_test/report', {'passed': True, 'text': 'é'})
        self.assertEqual(self.run_with(visit), ({'passed': True, 'text': 'é'}, []))

    def test_files_have_the_types_that_a_browser_needs(self):
        for name in ('b.html', 'a.js', 'a.wasm', 'a.bin'):
            self.file(name, name)
        got, missing = self.seen(['/b.html', '/a.js', '/a.wasm', '/a.bin?x=1'])
        self.assertEqual(got, [
            (200, 'text/html; charset=utf-8', 'b.html'),
            (200, 'text/javascript; charset=utf-8', 'a.js'),
            (200, 'application/wasm', 'a.wasm'), (200, 'application/octet-stream', 'a.bin')])
        self.assertEqual(missing, [])

    def test_a_mount_is_a_folder_or_one_file_and_the_longest_wins(self):
        self.file('page/a.js', 'page')
        self.file('page/lib/a.js', 'hidden')
        self.file('lib/a.js', 'lib')
        one = self.file('elsewhere/b.js', 'one')
        got, missing = self.seen(
            ['/a.js', '/lib/a.js', '/module.js', '/module.js/x', '/library'],
            [('/', self.dir + '/page'), ('/lib', self.dir + '/lib'), ('/module.js', one)])
        self.assertEqual([text for _, _, text in got], ['page', 'lib', 'one', '', ''])
        self.assertEqual(missing, ['/module.js/x', '/library'])

    def test_nothing_outside_a_mount_is_served(self):
        self.file('secret.txt', 'secret')
        self.file('site-2/secret.txt', 'secret')
        self.file('site/a.html')
        os.symlink(self.dir + '/secret.txt', self.dir + '/site/link.txt')
        paths = ['/%2e%2e/secret.txt', '/%2e%2e/site-2/secret.txt', '/link.txt',
                 '/' + self.dir + '/secret.txt']
        got, _ = self.seen(paths, [('/', self.dir + '/site')])
        self.assertEqual([status for status, _, _ in got], [404] * len(paths))

    def test_what_a_page_asks_for_in_vain_is_named_but_for_the_browsers_own_icon(self):
        self.assertEqual(self.seen(['/none.wasm', '/favicon.ico'])[1], ['/none.wasm'])

    def test_the_letters_of_this_system_are_served_and_missed(self):
        self.file('fonts/DejaVuSans.ttf', 'letters')
        with mock.patch.object(run_page, 'FONTS', self.dir + '/fonts'):
            got, missing = self.seen(['/_test/letters/DejaVuSans.ttf', '/_test/letters/none.ttf',
                                      '/_test/letters.js'])
        self.assertEqual([status for status, _, _ in got], [200, 404, 200])
        self.assertEqual(got[0][2], 'letters')
        self.assertIn('export async function dress', got[2][2])
        self.assertEqual(missing, ['/_test/letters/none.ttf'])

    def test_a_browser_that_ends_with_a_connection_open_is_no_trace(self):
        site, said = run_page.Site([], 'a.html', 5), io.StringIO()
        self.addCleanup(site.server_close)
        with contextlib.redirect_stderr(said):
            for error in (ConnectionResetError(104, 'reset'), ValueError('a fault')):
                try:
                    raise error
                except (ConnectionError, ValueError):
                    site.handle_error(None, ('127.0.0.1', 1))
        self.assertNotIn('ConnectionResetError', said.getvalue())
        self.assertIn('ValueError: a fault', said.getvalue())

    def test_the_first_report_counts(self):
        def visit(site):
            get(site + '/_test/frame')
            post(site + '/_test/report', {'passed': False, 'text': 'first'})
            post(site + '/_test/report', {'passed': True, 'text': 'second'})
        self.assertEqual(self.run_with(visit)[0], {'passed': False, 'text': 'first'})

    def test_a_report_has_one_address_and_a_size(self):
        def visit(site):
            get(site + '/_test/frame')
            post(site + '/elsewhere', {'passed': True, 'text': ''})
            with mock.patch.object(run_page, 'MOST_REPORT', 5):
                post(site + '/_test/report', {'passed': True, 'text': ''})
        self.assertIsNone(self.run_with(visit)[0])

    def test_a_connection_is_used_again_but_not_after_a_body_that_was_not_read(self):
        got = []

        def visit(site):
            link = http.client.HTTPConnection(site.removeprefix('http://'), timeout=10)
            for method, path, body in [('GET', '/_test/frame', None), ('GET', '/a.html', None),
                                       ('POST', '/elsewhere', b'GET / HTTP/1.1\r\n\r\n')]:
                link.request(method, path, body)
                answer = link.getresponse()
                answer.read()
                got.append((answer.status, link.sock is not None))
            link.close()
        self.file('a.html')
        self.run_with(visit)
        self.assertEqual(got, [(200, True), (200, True), (404, False)])

    def test_the_frame_has_not_loaded_before_the_report(self):
        order = []

        def visit(site):
            get(site + '/_test/frame')
            asked = threading.Thread(target=lambda: order.append(get(site + '/_test/hold')[0]))
            asked.start()
            asked.join(0.2)
            order.append('report')
            post(site + '/_test/report', {'passed': True, 'text': ''})
            asked.join(10)
        self.run_with(visit)
        self.assertEqual(order, ['report', 204])

    def test_a_browser_that_did_not_find_the_server_tries_again(self):
        def visit(site):
            if self.visits == 3:
                get(site + '/_test/frame')
                post(site + '/_test/report', {'passed': True, 'text': ''})
        self.assertEqual(self.run_with(visit), ({'passed': True, 'text': ''}, []))
        self.assertEqual(self.visits, 3)

    def test_a_page_that_was_opened_and_said_nothing_is_not_opened_again(self):
        self.assertEqual(self.run_with(lambda site: get(site + '/_test/frame')), (None, []))
        self.assertEqual(self.visits, 1)

    def test_a_page_that_names_the_tools_learns_where_they_are(self):
        self.file('a.html', '<script type="module">import {connect} from "/_test/tree.js"')
        got = []

        def visit(site):
            self.tools.folder = self.dir
            self.assertFalse(self.tools.reached())
            get(site + '/_test/frame')
            self.assertTrue(self.tools.reached())
            got.append(get(site + '/_test/tools')[0])
            self.file('profile/DevToolsActivePort', '4711\n/devtools/browser/x')
            got.append(get(site + '/_test/tools')[2])
            self.assertIn('export async function connect', get(site + '/_test/tree.js')[2])
            self.assertFalse(self.tools.done())
            post(site + '/_test/report', {'passed': True, 'text': ''})
            self.assertTrue(self.tools.done())
        self.assertEqual(self.run_with(visit)[1], [])
        self.assertEqual(got, [404, 'ws://127.0.0.1:4711/devtools/browser/x'])

    def test_another_page_has_no_tools(self):
        self.file('a.html', '<script type="module">import {report} from "/_test/page.js"')
        self.assertEqual(self.seen(['/_test/tools'])[0][0][0], 404)
        self.assertIsNone(self.tools)

    def test_the_attempts_end(self):
        report, missing = self.run_with(lambda site: None, attempts=2)
        self.assertEqual((report, missing), (None, ['the server itself, in 2 attempts']))
        self.assertEqual(self.visits, 2)


    def test_the_test_page_alone_has_said_js_in_a_line_of_its_own_text(self):
        page = '<!DOCTYPE html>\n<p>é\n'
        self.file('a.html', page)
        self.file('b.html', page)
        got, _ = self.seen(['/a.html?runner', '/b.html', '/_test/said.js'])
        said = '<script src="/_test/said.js"></script>'
        self.assertEqual(got[0][2], page.replace('html>', 'html>' + said))
        self.assertEqual(got[1][2], page)
        self.assertIn('unhandledrejection', got[2][2])
        self.assertEqual(run_page.with_said(b'<p>'), said.encode() + b'<p>')

    def test_what_the_page_wrote_is_told_when_no_report_comes(self):
        def visit(site):
            get(site + '/_test/frame')
            for i in range(run_page.MOST_SAID + 5):
                post(site + '/_test/said', 'error %d' % i)
        report, missing = self.run_with(visit)
        self.assertEqual(len(report['said']), run_page.MOST_SAID)
        self.assertEqual(run_page.judge({'said': ['error 0']}, ['/x'], 'text'), (1, [
            'no report from the page', 'not found: /x', 'it wrote an error: error 0']))
        self.assertEqual(missing, [])

        def reports(site):
            visit(site)
            post(site + '/_test/report', {'passed': True, 'text': 'é'})
        self.assertEqual(self.run_with(reports)[0], {'passed': True, 'text': 'é'})


# A frame in which no script runs, and a style sheet in it that may not be read: its error has
# no text in the browser's event. The frame may be there before the module runs.
MUTE = '''<!DOCTYPE html>
<script>const there = new Promise((done) => { window.shown = done; });</script>
<iframe sandbox="allow-same-origin" src="in.html" onload="shown()"></iframe>
<script type="module">
await there;
const inside = document.querySelector("iframe").contentDocument;
const link = inside.createElement("link");
Object.assign(link, { rel: "stylesheet", href: `//127.0.0.1:${location.port}/x.css` });
await new Promise((done) => { link.onload = link.onerror = done; inside.head.append(link); });
%s
</script>'''


@unittest.skipUnless(browser.find(), 'no headless browser on this machine')
class SaidTest(Tree):
    """What pages that fail report, in a browser."""

    def says(self, page, mode='', timeout='20'):
        self.file('a.html', page)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = run_page.main(['--mount', '/', self.dir, '--timeout', timeout,
                                    'a.html' + mode])
        self.assertEqual(status, 1, out.getvalue())
        return out.getvalue()

    def test_a_page_that_does_not_parse_says_so_at_once(self):
        said = self.says('<!DOCTYPE html>\n<script type="module">\nlet a = ;\n</script>')
        self.assertIn("Uncaught SyntaxError: Unexpected token ';'", said)
        self.assertIn('/a.html:3)', said)

    def test_a_script_that_is_not_there_is_told(self):
        said = self.says('<!DOCTYPE html><script type="module">import "/no.js";</script>')
        self.assertIn('the script of the page, or one that it imports, did not load', said)
        self.assertIn('not found: /no.js', said)

    def test_a_report_whose_connection_is_lost_is_sent_again_and_counts_once(self):
        takes = run_page.Request.do_POST
        for read in (False, True):  # whether the server had it before the connection ended
            for body, passed, text in (('report(true, "all");', 0, 'all'),
                                       ('report(false, "two");', 1, 'two'),
                                       ('throw Error("three");', 1, 'Error: three'),
                                       ('setTimeout(() => { throw Error("four"); });'
                                        'setTimeout(report, 20, true, "all");', 1,
                                        'Error: four')):
                left = [2]

                def loses(request, left=left, read=read):
                    if left[0] == 0:
                        takes(request)
                        return
                    left[0] -= 1
                    if read:
                        with mock.patch.object(request, 'answer'):
                            takes(request)
                    request.close_connection = True
                    request.connection.shutdown(socket.SHUT_RDWR)

                self.file('a.html', '<!DOCTYPE html><script type="module">'
                                    'import { report } from "/_test/page.js";%s</script>' % body)
                out = io.StringIO()
                with self.subTest(body=body, read=read), \
                        mock.patch.object(run_page.Request, 'do_POST', loses), \
                        contextlib.redirect_stdout(out):
                    status = run_page.main(['--mount', '/', self.dir, '--timeout', '10', 'a.html'])
                    self.assertEqual((status, left), (passed, [0]), out.getvalue())
                    self.assertIn(text, out.getvalue())
                    self.assertNotIn('Failed to fetch', out.getvalue())

    def test_what_is_seen_in_sight_and_reached_by_a_finger(self):
        self.file('in.html', '''<!DOCTYPE html><style>body { margin: 0 }
            div, a { position: absolute; left: 0; width: 80px; display: block }</style>
            <div id="top" style="top:0;height:20px"></div>
            <div id="last" style="top:180px;height:20px"></div>
            <div id="low" style="top:181px;height:20px;left:100px"></div>
            <div id="high" style="top:-1px;height:20px;left:100px"></div>
            <div id="far" style="top:500px;height:40px"></div>
            <div id="gone" style="top:40px;height:40px;visibility:hidden"></div>
            <div style="display:none"><b id="inside">b</b></div>
            <a id="big" style="top:60px;height:29px"><b style="display:block;height:29px"></b></a>
            <a id="slim" style="top:100px;height:27px"></a>
            <a id="under" style="top:130px;height:40px"></a>
            <div style="top:160px;height:10px"></div>
            <a id="over" style="top:130px;height:40px;left:200px"></a>
            <div style="top:130px;height:10px;left:200px"></div>''')
        self.file('a.html', '''<!DOCTYPE html>
            <iframe src="in.html" style="width:300px;height:200px;border:0"
                    onload="window.there = true"></iframe>
            <script type="module">
            import { inSight, isSeen, reached, report, until } from "/_test/page.js";
            await until(() => window.there, "the frame");
            const all = [...document.querySelector("iframe").contentDocument
                         .querySelectorAll("[id]")];
            const named = (is) => all.filter((each) => is(each)).map(({ id }) => id).join(" ");
            const taller = all.filter((each) => reached(each, 13)).map(({ id }) => id).join(" ");
            report(false, [named(isSeen), named(inSight), named((each) => reached(each)),
                           taller].join("|"));</script>''')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            run_page.main(['--mount', '/', self.dir, '--timeout', '20', 'a.html'])
        self.assertIn('\ntop last low high far big slim under over|top last big slim under over|'
                      'big|big slim\n', out.getvalue())

    def test_an_error_without_a_text_is_told_by_its_own_words(self):
        self.file('in.html', '<!DOCTYPE html>')
        self.file('x.css', 'p { color: red }')
        said = self.says(MUTE % 'inside.styleSheets[0].cssRules;')
        self.assertIn('an error (', said)
        self.assertIn('SecurityError: Failed to read', said)

    def test_a_style_sheet_that_did_not_arrive_is_named(self):
        self.file('in.html', '<!DOCTYPE html>')
        self.file('x.css', 'p { color: red }')
        said = self.says(MUTE % 'const { letters } = await import("/_test/page.js");'
                         'await letters(document.querySelector("iframe").contentWindow);',
                         '?runner')
        self.assertRegex(said, r'the style sheet http://127\.0\.0\.1:\d+/x\.css cannot be read')

    def test_a_wait_in_vain_names_what_the_frames_of_the_page_did_not_get(self):
        # The picture comes with the report; no.js is not there; the connection of lost.js ends.
        self.file('in.html', '<!DOCTYPE html><iframe src="deep.html"></iframe>'
                             '<link rel="stylesheet" href="x.css"><img src="/_test/hold">')
        self.file('deep.html', '<!DOCTYPE html><script src="no.js"></script>'
                               '<script src="lost.js"></script>')
        self.file('x.css', 'p { color: red }')
        answers = run_page.Request.do_GET

        def loses(request):
            if request.path != '/lost.js':
                answers(request)
                return
            request.close_connection = True
            request.connection.shutdown(socket.SHUT_RDWR)

        with mock.patch.object(run_page.Request, 'do_GET', loses):
            said = self.says('<!DOCTYPE html><iframe src="in.html"></iframe><script type="module">'
                             'import { until } from "/_test/page.js";'
                             'await until(() => false, "a sign", 1500);</script>')
        self.assertRegex(said, r'Error: waited in vain for a sign; /in\.html was still loading; '
                               r'/no\.js did not arrive \(404\); '
                               r'/lost\.js did not arrive \(no answer\)(\n| \()')
        self.assertNotIn('\n/lost.js did not arrive', said)  # nor in a line of its own

    def test_a_failure_of_any_kind_names_what_did_not_arrive(self):
        self.file('in.html', '<!DOCTYPE html><script src="no.js"></script>')
        for ends in ('report(false, "two");', 'throw Error("two");'):
            # The frame may be there before the module is, and the browser notes what the frame
            # did not get after the frame's load event: the failure waits for that note.
            said = self.says('<!DOCTYPE html><iframe src="in.html" onload="window.there = true">'
                             '</iframe><script type="module">'
                             'import { report, until } from "/_test/page.js";'
                             'await until(() => window.there && frames[0].performance'
                             '.getEntriesByType("resource")'
                             '.some((each) => each.name.endsWith("/no.js")), "the frame");'
                             + ends + '</script>')
            self.assertRegex(said, r'two(.|\n)*\n/no\.js did not arrive \(404\)\nnot found: ')

    def test_an_error_on_the_console_is_shown_when_no_report_comes(self):
        said = self.says('<!DOCTYPE html><script>console.error(new TypeError("bad"), 3)</script>',
                         timeout='1')
        self.assertIn('no report from the page\nit wrote an error: TypeError: bad', said)


class JudgeTest(unittest.TestCase):
    def judge(self, report, expected=None, missing=()):
        status, lines = run_page.judge(report, list(missing), expected)
        return status, '\n'.join(lines)

    def test_no_report_fails(self):
        self.assertEqual(self.judge(None), (1, 'no report from the page'))
        self.assertEqual(self.judge(None, missing=['/x']),
                         (1, 'no report from the page\nnot found: /x'))

    def test_a_page_fails_unless_it_says_that_it_passed(self):
        for passed in (False, None, 'yes', 1):
            self.assertEqual(self.judge({'passed': passed, 'text': 'why'}, 'why'),
                             (1, 'the page reports a failure:\nwhy'))
        self.assertEqual(self.judge({})[0], 1)

    def test_a_page_that_passed_shows_its_text(self):
        self.assertEqual(self.judge({'passed': True, 'text': 'text'}), (0, 'text'))

    def test_an_expected_text_is_compared_whole(self):
        self.assertEqual(self.judge({'passed': True, 'text': 'a\nb\n'}, 'a\nb\n'), (0, ''))
        for text in ('a\nb', 'a\nc\n', 'a\nb\n\n', ''):
            status, says = self.judge({'passed': True, 'text': text}, 'a\nb\n')
            self.assertEqual(status, 1, text)
            self.assertIn('the page gives another text:', says)
        self.assertIn('-b\n+c', self.judge({'passed': True, 'text': 'a\nc\n'}, 'a\nb\n')[1])

    def test_a_part_is_looked_for_in_whole_lines(self):
        expected = 'one: 11\ntwo: 2\nthree: 3\n'
        for text, status in (('two: 2\nthree: 3\n', 0), ('ne: 11\n', 1), ('one: 1\n', 1),
                             ('one: 11\nthree: 3\n', 1), ('two: 2\n', 0)):
            self.assertEqual(self.judge({'passed': True, 'text': text, 'part': True},
                                        expected)[0], status, text)
        self.assertEqual(self.judge({'passed': True, 'text': 'two: 2\n'}, expected)[0], 1)


class BrowserTest(Tree):
    def stand_in(self, script):
        """A program that takes a browser's options and runs SCRIPT, a line of a shell."""
        return self.file('browser', '#!/bin/sh\nfor a in "$@"; do case $a in\n'
                         '--screenshot=*) shot=${a#*=};;\n--user-data-dir=*) own=${a#*=};;\n'
                         'esac; done\n' + script + '\n', stat.S_IRWXU)

    def test_never_a_window_and_never_a_profile_that_a_person_has(self):
        for name, inside in (('edge', 'C:\\t\\run'), ('/x/shell', '/tmp/run')):
            for shot in (None, 'a.png'):
                words = browser.command(name, inside, 'http://x/', shot, (10, 20))
                self.assertIn('--headless=new', words)
                # With it one new connection in 14,000 fails on Windows.
                self.assertIn('--disable-features=TcpPortRandomizationWin', words)
                own = [w for w in words if w.startswith('--user-data-dir=')]
                self.assertEqual(own, ['--user-data-dir=' + inside + inside[2 if name == 'edge'
                                                                           else 0] + 'profile'])
                self.assertIn('--window-size=10,20', words)
                self.assertEqual(words[-1], 'http://x/')

    def test_scroll_bars_are_hidden_in_a_picture_alone(self):
        for shot in (None, 'a.png'):
            words = browser.command('edge', 'C:\\t', 'http://x/', shot, (10, 20))
            self.assertEqual('--hide-scrollbars' in words, shot is not None)
        words = browser.command('edge', 'C:\\t', 'http://x/', 'a.png', (10, 20), looks=['bars'])
        self.assertNotIn('--hide-scrollbars', words)

    def test_light_or_dark_is_what_a_person_asked_for(self):
        for looks, scheme in (((), []), (['dark'], [0]), (['light', 'bars'], [1])):
            words = browser.command('edge', 'C:\\t', 'http://x/', None, (10, 20), looks=looks)
            self.assertEqual([w for w in words if 'Scheme' in w],
                             ['--blink-settings=preferredColorScheme=%d' % n for n in scheme])

    def test_less_motion_is_what_a_person_asked_for(self):
        for looks in ((), ('calm',)):
            words = browser.command('edge', 'C:\\t', 'http://x/', None, (10, 20), looks=looks)
            self.assertEqual('--force-prefers-reduced-motion' in words, bool(looks))

    def test_a_screen_is_the_color_profile_of_the_browser(self):
        for screen, profile in ((None, []), ('srgb', ['--force-color-profile=srgb']),
                                ('p3', ['--force-color-profile=display-p3-d65'])):
            words = browser.command('edge', 'C:\\t', 'http://x/', None, (10, 20), screen)
            self.assertEqual([w for w in words if 'color' in w], profile)

    def test_the_tools_are_open_to_the_site_of_the_page_alone(self):
        tools = browser.Tools(lambda: True, lambda: True)
        words = browser.command('edge', 'C:\\t', 'http://x:1/a/b', None, (10, 20), None, tools)
        self.assertIn('--headless=new', words)
        self.assertIn('--user-data-dir=C:\\t\\profile', words)
        self.assertEqual([w for w in words if 'remote' in w],
                         ['--remote-debugging-port=0', '--remote-allow-origins=http://x:1'])
        self.assertNotIn('--dump-dom', words)
        self.assertEqual(words[-1], 'http://x:1/a/b')
        plain = browser.command('edge', 'C:\\t', 'http://x:1/a/b', None, (10, 20))
        self.assertEqual([w for w in plain if 'remote' in w], [])

    def test_a_visit_with_tools_ends_when_the_page_is_done(self):
        said = os.path.join(self.dir, 'said')
        name = self.stand_in('mkdir "$own"; echo $$ > ' + said + '; exec sleep 20')
        tools = browser.Tools(lambda: True, lambda: os.path.exists(said)
                              and Path(said).read_text(encoding='utf-8').endswith('\n'))
        self.assertTrue(browser.visit(name, 'http://x/', 8, tools=tools))
        with self.assertRaises(ProcessLookupError):
            os.kill(int(Path(said).read_text(encoding='utf-8')), 0)
        self.assertFalse(os.path.exists(tools.folder))

    def waited(self, reached, done_at=None, ends_at=None):
        """What Tools.wait gives with a timeout of 60, and after how many seconds, for a page
        that is done and a browser that ends at those."""
        now = [0]
        run = mock.Mock(poll=lambda: 0 if ends_at is not None and now[0] >= ends_at else None)
        tools = browser.Tools(lambda: reached,
                              lambda: done_at is not None and now[0] >= done_at)
        clock = mock.Mock(monotonic=lambda: now[0],
                          sleep=lambda _seconds: now.__setitem__(0, now[0] + 1))
        with mock.patch.object(browser, 'time', clock):
            return tools.wait(run, 60), now[0]

    def test_how_long_a_visit_with_tools_waits(self):
        self.assertEqual(self.waited(True, done_at=30), (True, 30))
        self.assertEqual(self.waited(True, ends_at=5), (True, 5))
        self.assertEqual(self.waited(True), (False, 61))
        self.assertEqual(self.waited(False), (False, 11))  # the browser found nobody

    def test_a_visit_ends_with_the_browser_and_leaves_no_folder(self):
        said = os.path.join(self.dir, 'said')
        name = self.stand_in('mkdir "$own"; echo "$own" > ' + said)
        self.assertTrue(browser.visit(name, 'http://x/', 20))
        own = Path(said).read_text(encoding='utf-8').strip()
        self.assertTrue(own.endswith('/profile'))
        self.assertFalse(os.path.exists(os.path.dirname(own)))

    def test_a_picture_is_kept(self):
        out = os.path.join(self.dir, 'out.png')
        self.assertTrue(browser.visit(self.stand_in('echo picture > "$shot"'), 'http://x/', 20,
                                      out))
        self.assertEqual(Path(out).read_text(encoding='utf-8'), 'picture\n')

    def test_a_browser_that_does_not_end_is_ended(self):
        said = os.path.join(self.dir, 'said')
        name = self.stand_in('echo $$ > ' + said + '; exec sleep 20')
        self.assertFalse(browser.visit(name, 'http://x/', 0.5))
        with self.assertRaises(ProcessLookupError):
            os.kill(int(Path(said).read_text(encoding='utf-8')), 0)

    def edge(self, script, seconds):
        """visit() with a stand-in for Edge: its result, and the names it ended on Windows."""
        os.mkdir(self.dir + '/temp')
        with mock.patch.object(browser, 'EDGE', self.stand_in(script)), \
                mock.patch.object(browser, 'said_by', lambda argv, cwd=None: argv[-1]), \
                mock.patch.object(browser, 'windows_temp', lambda: self.dir + '/temp'), \
                mock.patch.object(browser, 'end_windows') as ended:
            result = browser.visit('edge', 'http://x/', seconds)
        return result, [call.args[0] for call in ended.call_args_list]

    def test_only_the_processes_of_this_visit_are_ended_on_windows(self):
        result, ended = self.edge('exec sleep 20', 0.5)
        self.assertFalse(result)
        self.assertEqual(len(ended), 1)
        self.assertRegex(ended[0], r'^vtr-browser-\w+$')

    def test_nothing_is_ended_on_windows_after_a_visit_that_ended(self):
        self.assertEqual(self.edge('exit 0', 20), (True, []))

    def test_a_folder_that_is_held_for_a_moment_is_deleted_later(self):
        folder = os.path.join(self.dir, 'held')
        os.mkdir(folder)
        tries = []

        def rmtree(path, ignore_errors):
            tries.append(ignore_errors)
            if len(tries) == 3:
                os.rmdir(path)
        with mock.patch.object(browser.shutil, 'rmtree', rmtree):
            self.assertTrue(browser.remove(folder, pause=0))
            self.assertEqual(tries, [True] * 3)
            os.mkdir(folder)
            self.assertFalse(browser.remove(folder, attempts=2, pause=0))

    def test_edge_first_then_the_newest_shell_then_nothing(self):
        shells = [self.file('chromium_headless_shell-%d/l/chrome-headless-shell' % n)
                  for n in (1100, 1200)]
        pattern = self.dir + '/chromium_headless_shell-*/*/chrome-headless-shell'
        there, none = self.file('msedge.exe'), self.dir + '/none'
        for edge, wsl, glob, expected in (
                (there, '/bin/wslpath', pattern, 'edge'), (there, None, pattern, shells[1]),
                (none, '/bin/wslpath', pattern, shells[1]), (none, None, none, None)):
            with mock.patch.object(browser, 'EDGE', edge), \
                    mock.patch.object(browser, 'SHELLS', glob), \
                    mock.patch.object(browser.shutil, 'which', lambda _name, w=wsl: w):
                self.assertEqual(browser.find(), expected)


class MainTest(Tree):
    def main(self, found, report, *options):
        def visit(_browser, url, _seconds, _shot, _size, screen, tools, looks):
            self.screen = screen
            self.looks = looks
            self.tools = tools
            self.frame = get(url)[2]
            post(url.replace('frame', 'report'), report)
        out = io.StringIO()
        with mock.patch.object(browser, 'find', lambda: found), \
                mock.patch.object(browser, 'visit', visit), contextlib.redirect_stdout(out):
            status = run_page.main(['--mount', '/', self.dir, *options, 'a.html'])
        return status, out.getvalue()

    def test_no_browser_is_a_skip_that_says_so(self):
        status, says = self.main(None, {})
        self.assertEqual(status, 77)
        self.assertTrue(says.startswith('SKIP: no headless browser here'))

    def test_the_exit_status_is_the_pages(self):
        expected = self.file('a.txt', 'é\n')
        good = {'passed': True, 'text': 'é\n'}
        self.assertEqual(self.main('x', good, '--expect', expected)[0], 0)
        self.assertEqual(self.main('x', {**good, 'text': 'e\n'}, '--expect', expected)[0], 1)
        status, says = self.main('x', {**good, 'passed': False})
        self.assertEqual(status, 1)
        self.assertIn('a.html: FAILED', says)

    def test_what_the_page_says_becomes_the_expected_text_when_asked(self):
        expected, good = self.file('a.txt', 'old\n'), {'passed': True, 'text': 'é\n'}
        write = ['--expect', expected, '--write-expected']
        self.assertEqual(self.main('x', {**good, 'passed': False}, *write)[0], 1)
        self.assertEqual(Path(expected).read_text(encoding='utf-8'), 'old\n')
        status, says = self.main('x', good, *write)
        self.assertEqual(status, 0)
        self.assertIn('-old\n+é', says)
        self.assertEqual(Path(expected).read_text(encoding='utf-8'), 'é\n')
        self.assertIn('is the same', self.main('x', good, *write)[1])
        for wrong in (['--write-expected'], [*write, '--case', 'a']):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                self.main('x', good, *wrong)

    def test_a_case_goes_to_the_page_also_from_the_environment(self):
        for options, env in ((['--case', 'a b&c'], {}), ([], {'VTR_PAGE_CASE': 'a b&c'})):
            with mock.patch.dict(os.environ, env):
                self.main('x', {'passed': True, 'text': '', 'part': True}, *options)
            self.assertIn('src="/a.html?case=a%20b%26c"', self.frame)

    def test_the_browser_is_told_the_screen(self):
        self.main('x', {'passed': True, 'text': ''}, '--screen', 'p3')
        self.assertEqual((self.screen, self.looks), ('p3', ()))
        self.assertIsNone(self.tools)
        self.main('x', {'passed': True, 'text': ''}, '--calm')
        self.assertEqual(self.looks, ('calm',))

    def test_the_browser_is_given_the_tools_of_the_page(self):
        self.file('a.html', '/_test/tree.js')
        self.main('x', {'passed': True, 'text': ''})
        self.assertIsInstance(self.tools, browser.Tools)


if __name__ == '__main__':
    unittest.main()
