#!/usr/bin/env python3
"""Pages made from pieces in a real browser: does it find each value where the compiler said?

    web_page_browser.py PROGRAM [--seed N] [--count N]

PROGRAM (web_page_browser.cpp) writes pages, each with harmless values and with hostile ones, and
web_page_browser.html compares what the browser finds in them. It also shows pages whose values
name a server of another site, which is here: it counts what is asked of it. Exit status: 0 when
only the values differ and nothing was asked; 1 not; 77 without a browser, a skip for ctest."""
import argparse
import http.server
import subprocess
import sys
import threading
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parents[3] / 'tools'
sys.path[:0] = [str(TOOLS / 'browser'), str(TOOLS / 'netns')]
import run_dir  # noqa: E402
import run_page  # noqa: E402

PLANTED = '/planted'  # asked for by web_page_browser.html itself, first


class OtherSite(http.server.BaseHTTPRequestHandler):
    """Another site's server: it has nothing, and keeps what it was asked for."""
    protocol_version = 'HTTP/1.1'

    def log_message(self, *_):
        pass

    def do_GET(self):
        self.server.asked.append(self.path)
        self.send_response(404)
        self.send_header('Content-Length', '0')
        self.end_headers()

    do_POST = do_HEAD = do_OPTIONS = do_GET


def judge(status, asked):
    """(exit status, lines to print) of a run whose page ended with STATUS."""
    others = sorted({path for path in asked if not path.startswith(PLANTED)})
    lines = ['a value made the browser ask another site for %s' % path for path in others[:20]]
    if status == 0 and PLANTED not in asked:
        lines.append('what the page itself asked of the other site was not seen')
    return status or int(bool(lines)), lines


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('program', metavar='PROGRAM')
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--count', type=int, default=4000)
    args = parser.parse_args(argv)
    other = http.server.ThreadingHTTPServer(('127.0.0.1', 0), OtherSite)
    other.asked = []
    other.daemon_threads = True
    threading.Thread(target=other.serve_forever, args=(0.05,), daemon=True).start()
    port = str(other.server_port)
    pieces = Path(run_dir.make('web-page')) / 'pieces.json'
    with open(pieces, 'wb') as out:
        subprocess.run([args.program, str(args.seed), str(args.count), port], stdout=out,
                       check=True, timeout=60)
    status = run_page.main(['--mount', '/', str(HERE), '--mount', '/pieces.json', str(pieces),
                            'web_page_browser.html?other=' + port])
    other.shutdown()
    status, lines = judge(status, other.asked)
    for line in lines:
        print(line)
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
