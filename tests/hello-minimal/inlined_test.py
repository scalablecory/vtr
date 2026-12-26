#!/usr/bin/env python3
"""hello_inlined (inlined.cpp), whose handlers the compiler may inline: the error page of
each route names the handler that threw, with its place and its source line, in HTML and as
text. Without --arch PROGRAM is the Linux process, on loopback (ctest hello_inlined_linux);
with it, the UEFI image, on QEMU in hello-web's lab (hello_inlined_qemu).

usage: inlined_test.py PROGRAM [--arch x86_64|aarch64]
"""
import argparse
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'examples', 'hello-web', 'tests'))
import hello_lab  # noqa: E402  (first: it finds the tools' modules)
import netns  # noqa: E402

AT = r'inlined\.cpp:\d+'
FROM = (r'<i>thrown from</i> <b>%s\(\.\.\.\)</b> at <b>' + AT + r'</b><code>%s</code></p>')
SHADED = r'<div class="app"><b>%s\(\.\.\.\)</b> at <b>' + AT + r'</b><code>%s</code></div>\n'
# In the page's HTML the text follows the layout, so its patterns are looked for there too.
TEXT = r'^  #0 \* 0x[0-9a-f]+ %s\(\.\.\.\) at ' + AT + r'\n       %s\n'
ORDER = ('order', r'throw sold_out\{\};')
REFUND = ('refund', r'throw sold_out\{\};')
HOURS = ('shop::hours', r'throw closed\{\};')
ENTER = ('enter', r'throw closed\{\};')
PAGES = {
    '/order': (TEXT % ORDER, FROM % ORDER, SHADED % ORDER),
    '/refund': (TEXT % REFUND, FROM % REFUND, SHADED % REFUND),
    '/hours': tuple(p.replace(r'\(\.\.\.\)', r'\(\)') % HOURS for p in (TEXT, FROM, SHADED)),
    # enter() and visit() are the router's own code to the machine: calls of their own on the
    # page all the same, before the platform's.
    '/inlined': (TEXT % ENTER + r'       inlined into visit\(\.\.\.\) at ' + AT +
                 r'\n       enter\(s\);\n       inlined into \S.*\n  #1 0x',
                 FROM % ENTER,
                 SHADED % ENTER + SHADED % ('visit', r'enter\(s\);') +
                 r'<details><summary>\d+ platform calls'),
}


def page(url, accept):
    """The body of URL's answer, which must be a 500."""
    request = urllib.request.Request(url, headers={'Accept': accept})
    try:
        with urllib.request.urlopen(request, timeout=10) as answer:
            raise RuntimeError('%s: %d, wanted 500' % (url, answer.status))
    except urllib.error.HTTPError as e:
        with e:
            if e.code != 500:
                raise RuntimeError('%s: %d, wanted 500' % (url, e.code)) from e
            return e.read().decode()


def check(base):
    """Both routes' pages at BASE, as text and as HTML."""
    for path, (text, *layout) in PAGES.items():
        for accept, patterns in (('text/plain', (text,)), ('text/html', (text, *layout))):
            got = page(base + path, accept)
            for pattern in patterns:
                if not re.search(pattern, got, re.M):
                    raise RuntimeError('%s as %s lacks %s:\n%s' % (path, accept, pattern, got))


def linux(program):
    """The process on loopback in a network namespace of its own."""
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    with subprocess.Popen([program, '--port', '8080'], stdout=subprocess.PIPE,
                          text=True) as process:
        try:
            line = process.stdout.readline()
            if 'serving on http://127.0.0.1:8080/' not in line:
                raise RuntimeError('first line %r' % line)
            check('http://127.0.0.1:8080')
        finally:
            process.kill()


def image(program, arch):
    """The image on QEMU with a lease from the lab's DHCP server."""
    lab = hello_lab.Lab(ntp=False)
    lab.start_dnsmasq()
    out = lab.console()
    guest = subprocess.Popen(hello_lab.boot_command(program, arch, lab.tmp), stdout=out,
                             stderr=subprocess.STDOUT)
    try:
        end = time.monotonic() + 45
        leased = hello_lab.wait_for(out, guest, r'^address (192\.168\.100\.\d+) at ', end, 'lease')
        hello_lab.wait_for(out, guest, r'ready: serving HTTP on http://', end, 'HTTP listener')
        check('http://' + leased.group(1))
    finally:
        guest.kill()
        guest.wait()
        lab.stop()
    lab.done()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('program')
    ap.add_argument('--arch', choices=('x86_64', 'aarch64'))
    args = ap.parse_args()
    if args.arch:
        image(args.program, args.arch)
    else:
        linux(args.program)
    print('inlined ok: each handler named with its place and source line')


if __name__ == '__main__':
    main()
