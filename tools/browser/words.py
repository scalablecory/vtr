#!/usr/bin/env python3
"""Looks for words that cannot be read on the pages of a site, at the widths of windows.

    words.py --site DIR [--build PRESET:TARGET [--from DIR]] [--widths 1280,960,700,480,390,320]
             [--letters both|system|runner] [--sizes] [-j 2] [PATH...]

Opens each PATH, a page's address on the site, or every .html file below DIR, in a headless
browser, with all that a <details> holds open, and says at which widths words are cut off, beyond
the window or their box, or on each other (words.js has what each means and what is not told). It
does so in the letters of this system and in those of GitHub's runner, which are wider
(letters.js). It looks at a page as it is when it has loaded: a state that a click brings about is
for a page test, which can `import { reader } from "/_test/words.js"` and look after each click.

With --sizes also what makes a page wider than its window, controls that are lower than 24 pixels
for a finger, and type of less than 12 (`sizes` in words.js). What a page keeps so on purpose lies
in an element with data-kept="low" or data-kept="small-type": it is told as "kept" and is no fault.

A line for each fault, and at the end how many pages and texts were looked at. Exit status: 0 no
fault, 1 a fault or a page that could not be looked at, 77 no browser. Tests:
tools/tests/test_words.py; mutations: tools/tests/words_mutations.json."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import html
import json
from pathlib import Path
import re
import sys
import threading

import browser
import look
import run_page

WIDTHS = '1280,960,700,480,390,320'
FRAME = """<!DOCTYPE html><title>words</title>
<style>body{margin:0}iframe{display:block;border:0;height:900px}img{position:absolute}</style>
<iframe id="page" src="%s"></iframe><img src="/_test/hold" alt="">
<script type="module">
import { sizes, words } from "/_test/words.js";
import { dress } from "/_test/letters.js";
import { lacks, report, until } from "/_test/page.js";
const { widths, letters, measured } = %s, frame = document.getElementById("page"), out = [];
let looked = 0;
const rest = (ms) => new Promise((done) => setTimeout(done, ms));
try {
  frame.style.width = `${widths[0]}px`;
  await until(() => frame.contentWindow.location.href !== "about:blank" &&
              frame.contentDocument.readyState === "complete", "the page");
  const page = frame.contentWindow;
  await rest(300);
  await page.document.fonts.ready;
  const lost = lacks(window);
  for (const each of page.document.querySelectorAll("details")) each.open = true;
  for (const kind of letters) {
    if (kind === "runner") await dress(page);
    for (const wide of widths) {
      frame.style.width = `${wide}px`;
      await rest(100); // what the page draws for its new size
      const found = words(page);
      looked = Math.max(looked, found.looked);
      if (measured) found.push(...sizes(page));
      out.push(...found.map((fault) => [kind, wide, fault]));
    }
  }
  await report(true, JSON.stringify({ looked, lost, faults: out }));
} catch (error) { await report(false, String(error)); }
</script>"""


class Site(look.Site):
    """look.py's server, whose frame looks at the words of PATH."""

    def __init__(self, folder, path, widths, letters, measured=False):
        super().__init__(folder, look.picture('words / 1x1 wait=30'))
        self.frame = FRAME % (html.escape('/' + path.lstrip('/')), json.dumps(
            {'widths': widths, 'letters': letters, 'measured': measured}))


def pages(folder):
    """The addresses of the pages below FOLDER."""
    found = sorted(p.relative_to(folder).as_posix() for p in Path(folder).rglob('*.html'))
    return ['/' + (p.removesuffix('index.html') if ('/' + p).endswith('/index.html') else p)
            for p in found]


def told(faults, widths, letters):
    """The lines for FAULTS, [letters, width, text]: a text once, with where it is so."""
    where = {}
    for kind, wide, text in faults:
        where.setdefault(text, {}).setdefault(kind, []).append(wide)
    lines = []
    for text, kinds in where.items():
        at = {kind: ' '.join(map(str, wides)) if len(wides) < len(widths) else 'every width'
              for kind, wides in kinds.items()}
        if len(at) == len(letters) and len(set(at.values())) == 1:
            lines.append('%s: %s' % (next(iter(at.values())), text))
        else:
            lines += ['%s, letters of the %s: %s' % (wides, kind, text)
                      for kind, wides in at.items()]
    return lines


def look_at(folder, path, widths, letters, found, visit=browser.visit, measured=False):
    """(what was wrong, lines; how many texts were looked at, None when none were)."""
    site = Site(folder, path, widths, letters, measured)
    threading.Thread(target=site.serve_forever, args=(0.05,), daemon=True).start()
    try:
        for _ in range(6):  # Windows learns late of a new port (run_page.run)
            visit(found, 'http://localhost:%d/_test/frame' % site.server_port,
                  site.timeout_seconds + 20)
            if site.reached:
                break
    finally:
        site.shutdown()
        site.server_close()
    missing = ['not found: ' + name for name in dict.fromkeys(site.missing)]
    if not site.report:
        return missing + ['the page did not answer'], None
    if not site.report.get('passed'):
        return missing + site.new(str(site.report.get('text'))), None
    said = json.loads(site.report['text'])
    missing += site.new('\n'.join(said['lost']))
    if not said['looked']:
        return missing + ['no words are on it'], None
    return missing + told(said['faults'], widths, letters), said['looked']


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--site', required=True, type=Path, metavar='DIR')
    parser.add_argument('--build', metavar='PRESET:TARGET')
    parser.add_argument('--from', dest='built', type=Path, metavar='DIR')
    parser.add_argument('--widths', default=WIDTHS, metavar='W[,W]')
    parser.add_argument('--letters', choices=('both', 'system', 'runner'), default='both')
    parser.add_argument('--sizes', action='store_true')
    parser.add_argument('-j', dest='jobs', type=int, default=2, metavar='N')
    parser.add_argument('paths', nargs='*', metavar='PATH')
    args = parser.parse_args(argv)
    try:
        widths = [int(word) for word in args.widths.split(',')]
    except ValueError:
        widths = []
    if not widths or min(widths) < 1 or args.jobs < 1:
        parser.error('--widths takes numbers of pixels, W[,W], and -j 1 or more')
    letters = ['system', 'runner'] if args.letters == 'both' else [args.letters]
    try:
        if args.build and not look.build(args.build, args.built, args.site):
            return 1
    except look.Bad as bad:
        parser.error(str(bad))
    paths = args.paths or pages(args.site)
    if not paths:
        parser.error('no .html file is below %s' % args.site)
    found = browser.find()
    if found is None:
        print('SKIP: no headless browser here')
        return run_page.NO_BROWSER
    with ThreadPoolExecutor(args.jobs) as pool:
        all_of = list(pool.map(lambda path: look_at(args.site, path, widths, letters, found,
                                                    measured=args.sizes), paths))
    for path, (wrong, _) in zip(paths, all_of):
        for line in wrong:
            print('%s  %s' % (path, line))
    # Behind the widths and the letters; a word of the page comes later in the line.
    bad = [any(not re.match('[^:]*: kept, ', line) for line in wrong) for wrong, _ in all_of]
    done = [looked for _, looked in all_of if looked is not None]
    print('words: %d of %d page(s) looked at, %d text(s), %d wide, in %s: %d with a fault' % (
        len(done), len(paths), sum(done), len(widths), ' and '.join(
            {'system': "this system's letters", 'runner': "the runner's"}[kind]
            for kind in letters), sum(bad)))
    return 1 if any(bad) else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
