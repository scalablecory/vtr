#!/usr/bin/env python3
"""Runs a test page in a headless browser and checks what it reports.

    run_page.py --mount / DIR [--mount /lib DIR2 ...] [--expect FILE] [--timeout 60]
                [--shot FILE.png] [--size 1280x900] [--screen srgb|p3] [--calm]
                [--case WORDS] [--write-expected] PAGE

Serves the mounted folders on localhost (a mount can also name one file), opens PAGE in a frame and
waits for its report. The page imports `report` from /_test/page.js (page.js here). An error that it
does not catch, a script that does not parse too, is a report that failed (said.js, which the server
puts into PAGE), and when no report comes, what it wrote with console.error is printed. A page that
imports /_test/tree.js, too, can ask the browser what a screen reader gets, and press real keys; it
gives no picture. At the address PAGE?runner a page that calls `letters` (page.js) has the letters
of GitHub's runner, and one that never calls it fails. --calm is a person whose system asks for less
motion. --case runs the parts of the page (`part` in page.js) whose name has WORDS, and looks for
their text in FILE. --write-expected makes what the page reports the text of FILE and prints what
that changes. For a run by check.py both are in the environment: VTR_PAGE_CASE="a fault" and
VTR_PAGE_WRITE=1. Exit status: 0 the page passed, and with --expect its text is FILE's; 1 not; 77 no
browser on this machine, a skip for ctest. Tests: tools/tests/test_browser.py; mutations:
tools/tests/browser_mutations.json."""
import argparse
import contextlib
import difflib
import http.server
import json
import os
import re
import sys
import threading
import time
import urllib.parse
from pathlib import Path

import browser

HERE = os.path.dirname(os.path.abspath(__file__))
TYPES = {'.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8',
         '.css': 'text/css; charset=utf-8', '.wasm': 'application/wasm', '.svg': 'image/svg+xml',
         '.txt': 'text/plain; charset=utf-8'}
TREE = '/_test/tree.js'
SAID = '/_test/said.js'
OURS = ('/_test/page.js', '/_test/letters.js', '/_test/words.js', SAID, TREE)  # beside this file
# The letters of this system that letters.js asks for as /_test/letters/NAME.
FONTS = '/usr/share/fonts/truetype/dejavu'
MOST_REPORT = 16 << 20
MOST_SAID = 20  # lines of console.error that are kept
NO_BROWSER = 77  # ctest's SKIP_RETURN_CODE (cmake/vtr-wasm.cmake)

# The browser ends when this page has loaded, and /_test/hold, a picture to it, does not
# answer before the report is there.
FRAME = ('<!DOCTYPE html><title>test</title><style>body{margin:0}iframe{display:block;border:0;'
         'width:100vw;height:100vh}img{position:absolute}</style>'
         '<iframe src="/%s"></iframe><img src="/_test/hold" alt="">')


class Site(http.server.ThreadingHTTPServer):
    """The mounted folders, on a free port, and the report of the one page."""
    daemon_threads = True

    def __init__(self, mounts, page, timeout):
        super().__init__(('127.0.0.1', 0), Request)
        self.mounts = sorted([*mounts, ('/_test/letters', FONTS)], key=lambda m: -len(m[0]))
        self.frame = FRAME % page
        self.timeout_seconds = timeout
        self.reached = False  # the browser asked for the frame
        self.reported = threading.Event()
        self.report = None
        self.missing = []  # paths that were asked for and are not there
        self.said = []  # what the page wrote with console.error
        self.source = source = self.file_of('/' + page.split('?')[0])
        self.tools = None  # the browser's, for a page that names tree.js
        if source and TREE.encode() in Path(source).read_bytes():
            self.tools = browser.Tools(lambda: self.reached, self.reported.is_set)

    def handle_error(self, request, client_address):
        """Says nothing of a browser that ended with a connection open: a page's report is what
        counts, and the trace would stand above it as if it were the fault."""
        if not isinstance(sys.exception(), ConnectionError):
            super().handle_error(request, client_address)

    def file_of(self, path):
        """The file that PATH names, or None: never one outside of its mount."""
        for prefix, target in self.mounts:
            root = os.path.realpath(target)
            if os.path.isfile(root):
                if path == prefix:
                    return root
            elif path.startswith(prefix.rstrip('/') + '/'):
                below = path[len(prefix.rstrip('/')) + 1:]
                found = os.path.realpath(os.path.join(root, below))
                if found.startswith(root + os.sep) and os.path.isfile(found):
                    return found
        return None


def with_said(page):
    """The bytes of a test page with said.js as its first script, in a line that it has already:
    the browser's line numbers are the file's."""
    begin = re.match(rb'\s*(<!doctype[^>]*>)?', page, re.I).end()
    return page[:begin] + b'<script src="%s"></script>' % SAID.encode() + page[begin:]


class Request(http.server.BaseHTTPRequestHandler):
    """GET of a file, of the frame or of `hold`; POST of the report and of what the page says."""
    # Connections are used again: a page's test makes a hundred requests, and on Windows some of the
    # new connections failed (OPTIONS in browser.py).
    protocol_version = 'HTTP/1.1'
    disable_nagle_algorithm = True  # or the body waits 40 ms for the head to be acknowledged

    def log_message(self, *_):
        pass

    def answer(self, status, kind='text/plain', body=b''):
        with contextlib.suppress(ConnectionError):  # the browser has gone already
            self.send_response(status)
            self.send_header('Content-Type', kind)
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Cache-Control', 'no-store')
            if self.close_connection:
                self.send_header('Connection', 'close')
            self.end_headers()
            self.wfile.write(body)

    def do_GET(self):
        site = self.server
        path = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path)
        if path == '/_test/frame':
            site.reached = True
            self.answer(200, TYPES['.html'], site.frame.encode())
            return
        if path == '/_test/hold':
            site.reported.wait(site.timeout_seconds)
            self.answer(204)
            return
        if path == '/_test/tools':  # asked again until the browser has opened its port
            address = site.tools and site.tools.address()
            self.answer(200 if address else 404, body=(address or '').encode())
            return
        found = os.path.join(HERE, path[7:]) if path in OURS else site.file_of(path)
        if found is None:
            if path != '/favicon.ico':  # a browser asks for it on its own
                site.missing.append(path)
            self.answer(404)
            return
        body = Path(found).read_bytes()
        self.answer(200, TYPES.get(os.path.splitext(found)[1], 'application/octet-stream'),
                    with_said(body) if found == site.source else body)

    def do_POST(self):
        site = self.server
        length = int(self.headers.get('Content-Length', 0))
        if self.path not in ('/_test/report', '/_test/said') or length > MOST_REPORT:
            self.close_connection = True  # what was not read is no next request
            self.answer(404)
            return
        body = json.loads(self.rfile.read(length))
        if self.path == '/_test/said':
            site.said = [*site.said, str(body)][:MOST_SAID]
            self.answer(204)
            return
        if site.report is None:
            site.report = body
        site.reported.set()  # before the answer: whoever has that may ask whether it is done
        self.answer(204)


def run(mounts, page, timeout, visit, attempts=6):
    """(report, missing): the page's report, a dict, and the paths that were not there. When no
    report came it is None, or {'said': the lines that the page wrote with console.error}.
    VISIT(url, seconds, tools) opens a page, TOOLS a browser.Tools or None. Windows learns of a new
    port in WSL a moment after it is opened, and until then a browser there finds nobody: it tries
    again."""
    site = Site(mounts, page, timeout)
    threading.Thread(target=site.serve_forever, args=(0.05,), daemon=True).start()
    try:
        for _ in range(attempts):
            visit('http://localhost:%d/_test/frame' % site.server_port, timeout + 20, site.tools)
            if site.reached:
                break
        else:
            site.missing.append('the server itself, in %d attempts' % attempts)
        return site.report or ({'said': site.said} if site.said else None), site.missing
    finally:
        site.shutdown()
        site.server_close()


def judge(report, missing, expected):
    """(exit status, lines to print) for a REPORT; EXPECTED is a text, or None for any."""
    not_there = ['not found: ' + path for path in missing]
    if report is None or 'said' in report:
        said = (report or {}).get('said', [])
        return 1, ['no report from the page', *not_there, *(
            'it wrote an error: ' + line for line in said)]
    text = str(report.get('text', ''))
    if report.get('passed') is not True:
        return 1, ['the page reports a failure:', text, *not_there]
    if expected is None:
        return 0, [text] if text else []
    if text == expected or (report.get('part') and '\n' + text in '\n' + expected):
        return 0, []
    if report.get('part'):
        return 1, ['the expected text does not have this part so:', *text.splitlines()]
    return 1, ['the page gives another text:', *differences(expected, text)]


def differences(expected, text):
    changes = difflib.unified_diff(expected.splitlines(), text.splitlines(), 'expected',
                                   'the page', lineterm='', n=0)
    return [line[:200] for line in list(changes)[:20]]


def record(report, path):
    """Makes the text of REPORT, which passed, the expected one in PATH: the lines to print."""
    old = Path(path).read_text(encoding='utf-8') if os.path.exists(path) else ''
    text = str(report.get('text', ''))
    if text == old:
        return ['%s is the same' % path]
    Path(path).write_text(text, encoding='utf-8')
    return ['written to %s:' % path, *differences(old, text)]


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('page', metavar='PAGE')
    parser.add_argument('--mount', action='append', nargs=2, required=True,
                        metavar=('/PREFIX', 'DIR'))
    parser.add_argument('--expect', metavar='FILE')
    parser.add_argument('--timeout', type=float, default=60, metavar='SECONDS')
    parser.add_argument('--shot', metavar='PNG')
    parser.add_argument('--size', default='1280x900')
    parser.add_argument('--screen', choices=sorted(browser.SCREENS))
    parser.add_argument('--calm', action='store_true')
    parser.add_argument('--case', default=os.environ.get('VTR_PAGE_CASE'), metavar='WORDS')
    parser.add_argument('--write-expected', action='store_true',
                        default=os.environ.get('VTR_PAGE_WRITE') == '1')
    args = parser.parse_args(argv)
    if args.write_expected and (args.case or not args.expect):
        parser.error('--write-expected takes the whole page, and a file by --expect')
    found = browser.find()
    if found is None:
        print("SKIP: no headless browser here (Edge on Windows under WSL, or Playwright's "
              'Chromium shell)')
        return NO_BROWSER
    expected = None
    if args.expect and not args.write_expected:
        with open(args.expect, encoding='utf-8') as f:
            expected = f.read()
    width, height = (int(n) for n in args.size.split('x'))
    begun = time.monotonic()
    page = args.page
    if args.case:
        page += ('&' if '?' in page else '?') + 'case=' + urllib.parse.quote(args.case)
    report, missing = run(args.mount, page, args.timeout,
                          lambda url, seconds, tools: browser.visit(
                              found, url, seconds, args.shot, (width, height), args.screen, tools,
                              ('calm',) if args.calm else ()))
    status, lines = judge(report, missing, expected)
    if args.write_expected and status == 0:
        lines = record(report, args.expect)
    for line in lines:
        print(line)
    print('%s: %s (%.1f s)' % (args.page, 'FAILED' if status else 'passed',
                               time.monotonic() - begun))
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
