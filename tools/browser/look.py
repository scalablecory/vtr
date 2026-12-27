#!/usr/bin/env python3
"""Pictures of a site's pages, to look at while they are made.

    look.py --site DIR --out DIR [--build PRESET:TARGET [--from DIR]] PICTURE...

A PICTURE is one argument, "NAME PATH WIDTHxHEIGHT [WORD...]": PATH is the page's address on
the site, with its ? and #; the words are any of
    light | dark      what the person asked their system for (light)
    bars              with scroll bars
    runner            in the letters of GitHub's runner (letters.js)
    at=SELECTOR       scrolled to that element
    click=SELECTOR    that element is clicked first; more than one, in their order
    type=SELECTOR=TEXT  that field gets this text, in the same order; %20 is a space
    script=FILE       that file of JavaScript runs in the page, in the same order; it may await
    wait=SECONDS      before the picture (1)

It writes OUT/NAME.png and prints each path. --build builds first, through check.py; --from
then copies the built folder over DIR. The page is in a frame, so it can be narrower than a
browser's window. The old picture is deleted first, so one that is there is new.

--sheet FILE.png puts the pictures side by side on one, with their names, at half their size
(--scale N), and with --before DIR those of an earlier --out above them.

--both-letters makes each picture twice, NAME in the letters that the system has and beside it
NAME-runner in those of GitHub's runner, which are wider: words that fit in one are cut off in the
other. Exit status:
0 all made, 1 not (it says which, and what the site did not have), 77 no browser. Tests:
tools/tests/test_look.py; mutations: tools/tests/look_mutations.json."""
import argparse
import html
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import urllib.parse
from pathlib import Path

import browser
import run_page

CHECK = Path(__file__).resolve().parents[1] / 'check.py'
LEAST = 500  # a browser's window is no narrower
# /_test/hold keeps the browser from its picture until the frame reports, as in run_page.py.
FRAME = """<!DOCTYPE html><title>look</title>
<style>body{margin:0;background:#888}iframe{display:block;border:0}img{position:absolute}</style>
<iframe id="page" width="%d" height="%d" src="%s"></iframe><img src="/_test/hold" alt="">
<script>
const { at, clicks, runner, wait } = %s, page = document.getElementById("page");
const rest = (ms) => new Promise((done) => setTimeout(done, ms));
const say = async (passed, text) =>
  (await import("/_test/page.js")).send({ passed, text });
const none = (what) => { throw Error(`nothing is ${what}`); };
// Runs a script among the names of the page's window. Not by an element of the page: its policy may
// refuse one.
const Async = (async () => {}).constructor;
const put = (text) => new Async("page", `with (page) {${text}\n}`)(page.contentWindow)
  .catch((error) => { throw Error(`the script put into the page: ${error}`); });
page.onload = async () => {
  const find = (what) => page.contentDocument.querySelector(what) ?? none(what);
  try {
    await rest(300);
    if (runner) await (await import("/_test/letters.js")).dress(page.contentWindow);
    for (const [what, text] of clicks) {
      if (what === null) await put(text);
      else if (text === null) find(what).click();
      else {
        find(what).focus();
        find(what).value = text;
        find(what).dispatchEvent(new page.contentWindow.Event("input", { bubbles: true }));
      }
      await rest(200);
    }
    if (at) find(at).scrollIntoView();
    await rest(wait * 1000);
    const lost = (await import("/_test/page.js")).lacks(window);
    await say(lost.length === 0, lost.join("\\n"));
  } catch (error) { await say(false, error.message); }
};
</script>"""


LABEL, GAP = 24, 12  # of a sheet, in pixels
SHEET = """<!DOCTYPE html><meta charset="utf-8"><title>sheet</title><style>
body { margin: 0; background: #888; font: 14px/24px sans-serif }
p, div { position: absolute; margin: 0; overflow: hidden; white-space: nowrap }
img { transform-origin: 0 0 }
</style>
"""


class Bad(Exception):
    """An argument that is no picture."""


def picture(text):
    """What a PICTURE asks for, a dict."""
    parts = text.split()
    try:
        name, path, size = parts[:3]
        width, height = (int(n) for n in size.split('x'))
    except ValueError:
        raise Bad('not "NAME PATH WIDTHxHEIGHT [WORD...]": %s' % text) from None
    if '/' in name or width < 1 or height < 1:
        raise Bad('no such name or size: %s' % text)
    out = {'name': name, 'path': '/' + path.lstrip('/'), 'size': (width, height),
           'looks': ['light'], 'runner': False, 'at': '', 'clicks': [], 'wait': 1.0}
    for word in parts[3:]:
        key, _, value = word.partition('=')
        if word in ('light', 'dark'):
            out['looks'][0] = word
        elif word == 'bars':
            out['looks'].append(word)
        elif word == 'runner':
            out['runner'] = True
        elif key == 'at' and value:
            out['at'] = value
        elif key == 'click' and value:
            out['clicks'].append((value, None))
        elif key == 'type' and value.rpartition('=')[0]:
            where, _, typed = value.rpartition('=')
            out['clicks'].append((where, urllib.parse.unquote(typed)))
        elif key == 'script' and value:
            if not os.path.isfile(value):
                raise Bad('no such file: %s' % value)
            out['clicks'].append((None, Path(value).read_text(encoding='utf-8')))
        elif key == 'wait' and value.replace('.', '', 1).isdigit():
            out['wait'] = float(value)
        else:
            raise Bad('no such word: %s' % word)
    return out


def in_both(wanted):
    """The pictures WANTED, each without the word `runner` followed by the same with it."""
    out = []
    for want in wanted:
        out.append(want)
        if not want['runner']:
            out.append({**want, 'name': want['name'] + '-runner', 'runner': True})
    return out


def frame(want):
    """The page around the page of WANT, a picture()."""
    asked = json.dumps({key: want[key] for key in ('at', 'clicks', 'runner', 'wait')})
    return FRAME % (*want['size'], html.escape(want['path']), asked.replace('<', '\\u003c'))


class Site(run_page.Site):
    """run_page's server, whose frame is the picture's, and a folder's address its index."""

    def __init__(self, folder, want):
        super().__init__([('/', str(folder))], '', 30 + want['wait'])
        self.frame = frame(want)
        self.source = None  # the folder's pages are shown as they are, without said.js

    def file_of(self, path):
        return super().file_of(path + 'index.html' if path.endswith('/') else path)

    def new(self, text):
        """The lines of TEXT, but for what page.js says did not arrive because the site does not
        have it: the server names that itself. What is left was lost on its way."""
        return [line for line in text.splitlines()
                if urllib.parse.unquote(line.partition(' did not arrive (')[0]) not in self.missing]


def take(folder, out, want, found, visit=browser.visit):
    """Makes the picture WANT; returns what went wrong, lines, none when it is there."""
    path = Path(out) / (want['name'] + '.png')
    path.unlink(missing_ok=True)
    site = Site(folder, want)
    threading.Thread(target=site.serve_forever, args=(0.05,), daemon=True).start()
    size = (max(want['size'][0], LEAST), want['size'][1])
    try:
        for _ in range(6):  # Windows learns late of a new port (run_page.run)
            visit(found, 'http://localhost:%d/_test/frame' % site.server_port,
                  site.timeout_seconds + 20, str(path), size, looks=want['looks'])
            if site.reached:
                break
    finally:
        site.shutdown()
        site.server_close()
    wrong = ['not found: ' + urllib.parse.quote(name) for name in site.missing]
    if not site.report:
        wrong.append('no report from the page: the picture may show it half done')
    elif not site.report.get('passed'):
        wrong += site.new(str(site.report.get('text')))
    if not path.exists():
        wrong.append('no picture')
    return wrong


def layout(wanted, rows, scale):
    """The page that shows the pictures WANTED side by side, a row for each (label, folder) of
    ROWS: (its text, its width, its height)."""
    out, y, right = [], 0, 0
    for label, folder in rows:
        x = 0
        for want in wanted:
            width, height = (max(1, round(n * scale)) for n in want['size'])
            out.append(
                '<p style="left:%dpx;top:%dpx;width:%dpx">%s</p><div style="left:%dpx;top:%dpx;'
                'width:%dpx;height:%dpx"><img src="%s/%s.png" alt="none" style="transform:'
                'scale(%g)"></div>' % (
                    x, y, width, html.escape(' '.join([want['name'], label]).strip()), x,
                    y + LABEL, width, height, folder, urllib.parse.quote(want['name']), scale))
            x += width + GAP
        right = max(right, x - GAP)
        y += LABEL + GAP + max(round(want['size'][1] * scale) for want in wanted)
    return SHEET + '\n'.join(out), right, y - GAP


def sheet(path, wanted, out, before, scale, found, visit=browser.visit):
    """Puts the pictures WANTED of the folder OUT on one, PATH, above them those that the folder
    BEFORE (or None) has of the same names. Returns what went wrong, lines."""
    rows = [('before', 'before', before), ('after', 'after', out)] if before else [('', 'now', out)]
    text, width, height = layout(wanted, [(label, folder) for label, folder, _ in rows], scale)
    with tempfile.TemporaryDirectory() as site:
        Path(site, 'index.html').write_text(text, encoding='utf-8')
        for _, folder, source in rows:
            os.mkdir(os.path.join(site, folder))
            for want in wanted:
                one = Path(source, want['name'] + '.png')
                if one.exists():
                    shutil.copy(one, os.path.join(site, folder))
        return take(site, path.parent, picture('%s / %dx%d wait=0' % (path.stem, width, height)),
                    found, visit)


def build(target, built, folder):
    """Builds PRESET:TARGET, and copies the folder BUILT, if one is named, to FOLDER."""
    preset, _, name = target.partition(':')
    if not name:
        raise Bad('--build takes PRESET:TARGET')
    if subprocess.run([sys.executable, CHECK, 'build', '-p', preset, name], check=False).returncode:
        return False
    if built:
        shutil.rmtree(folder, ignore_errors=True)
        shutil.copytree(built, folder)
    return True


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--site', required=True, type=Path, metavar='DIR')
    parser.add_argument('--out', required=True, type=Path, metavar='DIR')
    parser.add_argument('--build', metavar='PRESET:TARGET')
    parser.add_argument('--from', dest='built', type=Path, metavar='DIR')
    parser.add_argument('pictures', nargs='+', metavar='PICTURE')
    parser.add_argument('--both-letters', action='store_true')
    parser.add_argument('--sheet', type=Path, metavar='FILE.png')
    parser.add_argument('--before', type=Path, metavar='DIR')
    parser.add_argument('--scale', type=float, default=0.5, metavar='N')
    args = parser.parse_args(argv)
    if args.before and not args.sheet:
        parser.error('--before goes with --sheet')
    if args.sheet and (args.sheet.suffix != '.png' or ' ' in args.sheet.name or args.scale <= 0):
        parser.error('--sheet takes a FILE.png without a space in its name, --scale more than 0')
    try:
        wanted = [picture(text) for text in args.pictures]
        wanted = in_both(wanted) if args.both_letters else wanted
        names = [want['name'] for want in wanted]
        if len(set(names)) < len(names):
            raise Bad('two pictures of one name: %s' % ', '.join(names))
        if args.sheet and args.sheet.resolve() in [
                (args.out / (want['name'] + '.png')).resolve() for want in wanted]:
            raise Bad('--sheet is one of the pictures: %s' % args.sheet)
        if args.build and not build(args.build, args.built, args.site):
            return 1
    except Bad as bad:
        parser.error(str(bad))
    found = browser.find()
    if found is None:
        print('SKIP: no headless browser here')
        return run_page.NO_BROWSER
    os.makedirs(args.out, exist_ok=True)
    status = 0
    for want in wanted:
        wrong = take(args.site, args.out, want, found)
        print('%s%s' % (args.out / (want['name'] + '.png'), ''.join('\n  ' + w for w in wrong)))
        status = 1 if wrong else status
    if args.sheet:
        wrong = sheet(args.sheet, wanted, args.out, args.before, args.scale, found)
        print('%s%s' % (args.sheet, ''.join('\n  ' + w for w in wrong)))
        status = 1 if wrong else status
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
