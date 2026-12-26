#!/usr/bin/env python3
"""Retakes hello-web's two pictures of the error page alone (examples/hello-web/docs/), where
screenshots.py cannot run: it needs Playwright's Chromium, for the dashboard. And keeps the page
of the first as the image sent it, for the website (error-page-fail.html).

usage: tools/screenshots/error_pages.py [--image IMG] [--no-build] [--out DIR]
                                        [--page-width PX]

It builds hello_web on kvm-x86_64, boots the image in the lab of hello-web's tests (a network
namespace; hello_lab.py), and saves what it answers to a browser's GET of the failing routes.
Those files, unchanged, are then shown by the headless browser that tools/browser/ finds (Edge
under WSL, or Playwright's) and the pictures cropped to what they show. In DIR/README.md the two
captions get their new sizes, and a last paragraph says how and from which build the two were
taken; the other pictures and lines stay. A whole run of screenshots.py writes all of them anew,
but not the page. No time is measured, so there is no measurement lock. A page that holds a home
directory's path, this machine's or user's name or a network address is refused.

Without a PNG optimizer it refuses, as screenshots.py does (decision 0111). Exit status: 0, 1 with
the reason, 77 no browser. Tests: tools/tests/test_error_pages.py; mutations:
tools/tests/error_pages_mutations.json."""
import argparse
import datetime
import getpass
import ipaddress
import os
import re
import socket
import subprocess
import sys
import tempfile
import time

import screenshots as shots

sys.path.insert(0, os.path.join(shots.ROOT, 'tools', 'browser'))
import browser  # noqa: E402  (tools/browser)
import look  # noqa: E402

NO_BROWSER = 77
TALLEST = 3000  # a page's height before the crop, in pixels
READY = re.compile(r'ready: vtr\.local serving HTTP')
RETAKEN = 'The two pictures of the error page were taken again'
KEPT = 'error-page-fail.png'  # the picture whose page is kept too, as .html


def pages():
    """[(picture, the file its page is kept as, the route)], from screenshots.py's own lists."""
    routes = {what[4]: what[1] for kind, what in shots.TRAFFIC if kind == 'h1' and what[4]}
    return [(name, kept, routes[kept]) for name, kept, _ in shots.SHOTS if kept in routes]


def fetch(image, folder):
    """Boots IMAGE and saves the answer to each failing route in FOLDER, byte for byte. It
    starts this program again in a network namespace, in which it must be all there is to do."""
    lab = shots.lab.Lab()
    lab.start_dnsmasq()
    out = lab.console()
    guest = subprocess.Popen(shots.lab.boot_command(image, 'x86_64', lab.tmp), stdout=out,
                             stderr=subprocess.STDOUT)
    try:
        if not shots.lab.wait_console(out, READY, 60, guest):
            raise RuntimeError('no ready line on the console')
        address = shots.lab.netns.resolve('vtr', time.time() + 20)
        for _, kept, route in pages():
            save_answer(address, route, os.path.join(folder, kept))
    finally:
        guest.kill()
        guest.wait()
        lab.stop()
    lab.done()


def save_answer(address, route, path, run=subprocess.run):
    """The page that ADDRESS answers ROUTE with, asked for as a browser does, in PATH."""
    got = run(['curl', '-sS', '--max-time', '10', '-H', 'Accept: text/html', '-o', path,
               '-w', '%{http_code} %{content_type}', 'http://%s%s' % (address, route)],
              capture_output=True, text=True, check=False)
    if got.stdout != '500 text/html; charset=utf-8':
        raise RuntimeError('GET %s: %r %s' % (route, got.stdout, got.stderr.strip()))


def private(text, names):
    """What TEXT holds that a published page must not: the path of a home directory, one of
    NAMES as a word, or an IP or Ethernet address."""
    found = re.findall(r'(?:/home/|/Users/|/root\b|\b[A-Za-z]:\\)[^\s<"]*', text)
    for name in filter(None, names):
        found += re.findall(r'(?i)(?<![\w-])%s(?![\w-])' % re.escape(name), text)
    found += re.findall(r'(?i)\b(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}\b', text)
    # The C++ names in the page have "::" too, but beside other letters.
    for word in re.findall(r'(?<![\w:.])[0-9A-Fa-f:.]*[0-9A-Fa-f](?:::)?(?![\w:]|\.\w)', text):
        try:
            ipaddress.ip_address(word)
        except ValueError:
            continue
        found.append(word)
    return found


def kept_page(path):
    """The bytes of the answer in PATH, which a page of the website shows."""
    with open(path, 'rb') as f:
        page = f.read()
    machine = socket.gethostname()
    held = private(page.decode('utf-8'), [machine, machine.split('.')[0], getpass.getuser()])
    if held:
        raise RuntimeError('the page is not to be published with %s' % ', '.join(held))
    return page


def show(folder, kept, width, found, take=look.take):
    """The page KEPT in FOLDER as FOUND shows it, WIDTH pixels wide and cropped to what it
    shows: (width, height, rgb)."""
    want = look.picture('page %s %dx%d light' % (kept, width, TALLEST))
    wrong = take(folder, folder, want, found)
    if wrong:
        raise RuntimeError('%s: %s' % (kept, '; '.join(wrong)))
    w, h, rgb = shots.png.read_png(os.path.join(folder, 'page.png'))
    # The page alone: a narrow one is in a window wider than it (look.LEAST).
    w, h, rgb = shots.png.crop(w, h, rgb, (0, 0, width, h))
    return shots.png.crop(w, h, rgb, shots.png.content_box(w, h, rgb, 12))


def recaption(text, sizes, note):
    """docs/README.md's TEXT with the captions of SIZES ({picture: bytes}) made new, and NOTE as
    its last paragraph, in the place of an earlier one."""
    captions = {name: caption for name, _, caption in shots.SHOTS}
    for name, size in sizes.items():
        line = '- `%s` (%d bytes): %s' % (name, size, captions[name])
        text, count = re.subn(r'(?m)^- `%s` \(\d+ bytes\): .*$' % re.escape(name),
                              lambda _: line, text)  # noqa: B023  (used at once)
        if count != 1:
            raise RuntimeError('README.md has %d captions of %s' % (count, name))
    text = re.sub(r'\n%s[^\n]*\n' % re.escape(RETAKEN), '', text)
    return text + '\n' + note + '\n'


def note(day, build, width):
    """How the pictures were taken."""
    return ('%s on %s, by `tools/screenshots/error_pages.py`: the answers of hello_web on %s, '
            'built at %s and booted under QEMU, saved by curl and shown unchanged by a headless '
            'browser, %d pixels wide.' % (RETAKEN, day, shots.PRESET, build, width))


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--image', default=shots.IMAGE)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--out', default=shots.OUT)
    parser.add_argument('--page-width', type=int, default=760)
    parser.add_argument('--fetch', metavar='DIR', help='only save the pages in DIR')
    return parser.parse_args(argv)


def main(argv):
    args = parse_args(argv)
    if args.fetch:
        fetch(args.image, args.fetch)
        return 0
    optimizer = shots.png.find_optimizer()
    if optimizer is None:
        print('error_pages: no PNG optimizer (oxipng, zopflipng or optipng): tools/README.md says '
              'how to install oxipng', file=sys.stderr)
        return 1
    found = browser.find()
    if found is None:
        print('SKIP: no headless browser here')
        return NO_BROWSER
    if not args.no_build:
        subprocess.run([sys.executable, os.path.join(shots.ROOT, 'tools', 'check.py'), 'build',
                        '-p', shots.PRESET, 'hello_web'], check=True)
    build = shots.build_note()
    pictures = {}
    # Every picture is there before the first file of --out changes.
    with tempfile.TemporaryDirectory(prefix='vtr-error-pages-') as folder:
        subprocess.run([sys.executable, os.path.abspath(__file__), '--fetch', folder, '--image',
                        os.path.abspath(args.image)], check=True)
        for name, kept, _ in pages():
            pictures[name] = show(folder, kept, args.page_width, found)
            if name == KEPT:
                page = kept_page(os.path.join(folder, kept))
    with open(os.path.join(args.out, KEPT.replace('.png', '.html')), 'wb') as f:
        f.write(page)
    sizes = {}
    for name, picture in pictures.items():
        sizes[name] = shots.save(picture, os.path.join(args.out, name), optimizer)
    record = os.path.join(args.out, 'README.md')
    with open(record, encoding='utf-8') as f:
        text = f.read()
    text = recaption(text, sizes, note(datetime.date.today().isoformat(), build, args.page_width))
    with open(record, 'w', encoding='utf-8') as f:
        f.write(text)
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv[1:]))
    except (RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit('error_pages FAILED: %s' % error)
