#!/usr/bin/env python3
"""Makes the website in a directory: page/ with what the tree knows filled in, and beside it the
theme studio and what the page of Contour runs.

    make_site.py --out DIR --studio DIR --contour DIR [--address URL]

The target `website` runs it. The two folders are those that the targets theme_studio_site and
contour_page_site make. {{name}} in a page stands for a value that is read from the tree:
hello.cpp, the root README's license, the showcase's sizes, the recording and what its last
frame says, and the lists of lists.py. Whatever is not found there, or has another shape than
expected, ends the run with a message, and no site is made. ADDRESS is where the site will be,
for the picture that a link to it shows elsewhere; nothing on the site depends on it. Tests:
tests/make_site_test.py."""
import argparse
import html
import importlib.util
import re
import shutil
import struct
import sys
import tomllib
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import lists  # noqa: E402
import measured  # noqa: E402
import opening  # noqa: E402
import routes  # noqa: E402
import sample  # noqa: E402
import song  # noqa: E402
import tree  # noqa: E402
from tree import REPOSITORY, ROOT, Stale, one, prose, read  # noqa: E402

ADDRESS = 'https://scalablecory.github.io/vtr/'
DOCS = 'examples/hello-web/docs/'
# What with_way looks for.
STUDIO_ROOT = '<html lang="en">\n'
STUDIO_HEAD = '<link rel="stylesheet" href="site.css">\n'
STUDIO_BODY = '<header class="top small">\n'
ZONES = ['Web', 'Network', 'Time']  # colors.cpp of hello-web
# The console's "display:" line of the recording, which screenshots.py keeps beside the
# pictures: the screen's lanes, its zones' weights and its code corner (screen_text.py's
# zoned_shape and zoned_code), read from it rather than copied here.
DISPLAY_LINE = 'display-line.txt'


def pixels(path):
    """(width, height, RGB bytes) of a PNG of 8 bits, with a palette or without."""
    data = Path(path).read_bytes()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise Stale('%s is no PNG' % path)
    at, packed, palette = 8, b'', None
    while at < len(data):
        length, kind = struct.unpack('>I4s', data[at:at + 8])
        body = data[at + 8:at + 8 + length]
        if kind == b'IHDR':
            width, height, depth, color, _, _, interlaced = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            palette = [body[i:i + 3] for i in range(0, length, 3)]
        elif kind == b'IDAT':
            packed += body
        at += length + 12
    if depth != 8 or interlaced or color not in (2, 3):
        raise Stale('%s: a kind of PNG that is not read here' % path)
    step = 3 if color == 2 else 1
    flat, before, out = zlib.decompress(packed), bytearray(width * step), []
    for y in range(height):
        start = y * (width * step + 1)
        row = bytearray(flat[start + 1:start + 1 + width * step])
        unfilter(flat[start], row, before, step)
        out.append(row if color == 2 else b''.join(palette[i] for i in row))
        before = row
    return width, height, b''.join(out)


def unfilter(kind, row, above, step):
    """Takes a PNG row's filter back, in place (PNG, section 9)."""
    for x in range(len(row)):
        left = row[x - step] if x >= step else 0
        corner = above[x - step] if x >= step else 0
        up = above[x]
        guess = left + up - corner
        near = min((abs(guess - left), 0, left), (abs(guess - up), 1, up),
                   (abs(guess - corner), 2, corner))[2]
        row[x] = (row[x] + (0, left, up, (left + up) // 2, near)[kind]) & 255


def screen_reader():
    """tools/test-runner/screen_text.py, which reads such a screen in the tests of the image."""
    spec = importlib.util.spec_from_file_location(
        'screen_text', ROOT / 'tools/test-runner/screen_text.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Screen:
    """The recording's last frame, read back: each row's text and place."""

    def __init__(self, path):
        reader = screen_reader()
        self.width, self.height, rgb = pixels(path)
        line = Path(path).with_name(DISPLAY_LINE)
        shape = reader.zoned_shape(line.read_text()) if line.exists() else None
        if not shape or shape[:2] != (self.width, self.height) or len(shape[4]) != len(ZONES):
            raise Stale('%s: no display line of a %dx%d screen of %d zones beside it'
                        % (path, self.width, self.height, len(ZONES)))
        self.lane_count, weights = shape[3], shape[4]
        code = reader.zoned_code(line.read_text())
        zones = reader.read_zones(rgb, self.width, self.height, self.lane_count, weights,
                                  code=code)
        places, scale, high = reader.zoned_layout(self.width, self.height, self.lane_count,
                                                  weights, code=code)
        self.bar = reader.L['status_height'] * scale
        self.rows = []  # (text, (x, y, width, height))
        corner = reader.zoned_places(self.width, self.height, self.lane_count, weights,
                                     code=code)[2]
        for (left, top, wide, _), rows in zip(places, zones):
            for i, row in enumerate(rows):
                if row:
                    text = '%s %s: %s' % (row['category'], row['label'], row['words'])
                    y = top + i * high  # a row beside the code's corner stops short of it
                    self.rows.append(
                        (text, (left, y, reader.row_width(corner, left, y, wide, high), high)))
        self.lanes = self.find_lanes(reader, rgb, scale)
        self.text = '\n'.join([reader.read_status(rgb, self.width, self.height),
                               reader.read_counts(rgb, self.width, self.height),
                               reader.zones_text(zones, ZONES)])
        if '\ufffd' in self.text or not self.rows:
            raise Stale('%s is not read as a screen of hello-web' % path)

    def find_lanes(self, reader, rgb, scale):
        """The place of each lane: the runs of rows with the mark of "now" at their end (the
        tracks run to the margin less the live counts)."""
        x = self.width - (reader.L['margin'] + reader.L['lane_counts']) * scale - scale
        top = reader.LANE_TOP * scale
        end = top + self.lane_count * reader.L['lane_pitch'] * scale
        dark = [y for y in range(top, end + 1)
                if sum(rgb[(y * self.width + x) * 3:(y * self.width + x) * 3 + 3]) < 300]
        runs = [(a + 1, b - a - 1) for a, b in zip([top - 1, *dark], dark) if b - a > 4]
        if len(runs) != self.lane_count:
            raise Stale('the recorded screen has %d lanes, not %d'
                        % (len(runs), self.lane_count))
        left = reader.L['margin'] * scale - 6
        return [(left, y - 3, self.width - 2 * left, high + 6) for y, high in runs]

    def matching(self, line):
        """The rows that LINE, a table of lines.toml, is about."""
        found = [row for row in self.rows if 'rows' in line and re.search(line['rows'], row[0])]
        if 'rows' in line and not found:
            raise Stale('no row of the recorded screen matches ' + line['rows'])
        return found

    def places(self, line):
        """Where the screen shows what LINE is about."""
        out = []
        if line.get('where') == 'all':
            return [(0, 0, self.width, self.height)]
        if line.get('where') == 'status':
            out.append((0, 0, self.width, self.bar))
        out += [self.lanes[i] for i in line.get('lanes', [])]
        return out + [place for _, place in self.matching(line)]

    def shown(self, line, most=4):
        """Up to MOST of its rows as text, for where the picture is too small to read."""
        return [re.sub(r': $', '', text) for text, _ in self.matching(line)[:most]]


def sizes(showcase):
    """The groups (name, KB, rows) of the showcase's table, each row (part, contents, KB), in
    its order, and the text around the table."""
    block, = one(r'## What is in the image\n(.*?)<!-- end generated -->', showcase,
                 "the showcase's sizes", re.S)
    groups = []
    for bold, name, what, kb in re.findall(
            r'^\| (\*\*)?(\w.*?)(?:\*\*)? \| (.*?) ?\| (?:\*\*)?([\d,.]+) KB(?:\*\*)? \|$',
            block, re.M):
        size = float(kb.replace(',', ''))
        if bold:
            groups.append((name, size, []))
        elif groups:
            groups[-1][2].append((name, what, size))
    if len(groups) < 2 or groups.pop()[0] != 'Total' or not all(rows for _, _, rows in groups):
        raise Stale("the showcase's table of sizes")
    return groups, block


def bar(sizes, most):
    """SIZES as pieces of one bar, on a scale that ends at MOST."""
    scale, at, pieces = 100 / most, 0, ''
    for size in sizes:  # a gap of 0.4 between two pieces
        pieces += '<rect x="%.2f" width="%.2f" height="8"/>' % (
            at * scale, max(size * scale - 0.4, 0.2))
        at += size
    return ('<svg viewBox="0 0 100 8" preserveAspectRatio="none" aria-hidden="true">%s</svg>'
            % pieces)


def size_groups(groups):
    """The groups on the page: each says its sum and its parts, and opens to their rows."""
    most = max(total for _, total, _ in groups)
    out = []
    for name, total, rows in groups:
        parts = ', '.join(part for part, _, _ in rows)
        out.append('<details><summary><b>%s</b> <small>%s</small> <span>%s<i>%.1f KB</i></span>'
                   '</summary>\n<table aria-label="%s">' % (
                       html.escape(name), html.escape(parts),
                       bar([size for _, _, size in rows], most), total, html.escape(name)))
        out += ['<tr><th scope="row">%s</th><td>%s</td><td><span>%s<i>%.1f KB</i></span></td></tr>'
                % (html.escape(part), prose(what), bar([size], most), size)
                for part, what, size in rows]
        out.append('</table></details>')
    return '\n'.join(out)


def options(program, screen, groups):
    """(app_main as HTML with a mark on each line that lines.toml explains, how many lines it
    has, those explanations as a list)."""
    main = program[program.index('int vtr::platform::app_main()'):].rstrip('\n')
    known = tomllib.loads((HERE / 'lines.toml').read_text(encoding='utf-8'))
    size_of = {part: size for _, _, rows in groups for part, _, size in rows}
    code, list_of = [], []
    for text in main.split('\n'):
        inner = text.strip()
        name = next((name for name in known if inner.startswith(name)), None)
        if name is None:
            if text.startswith('    '):
                raise Stale('lines.toml has nothing for ' + inner)
            code.append(html.escape(text, quote=False))
            continue
        line = known.pop(name)
        places = screen.places(line)
        if not places and 'unseen' not in line:
            raise Stale('lines.toml: %s is not on the screen, and "unseen" is missing' % name)
        parts = line.get('parts', [])
        if not set(parts) <= set(size_of):
            raise Stale('%s: the table of sizes has no row %s' % (
                name, ', '.join(sorted(set(parts) - set(size_of)))))
        said = prose(line['says']) + (' ' + prose(line['unseen']) if 'unseen' in line else '')
        if parts:
            total = sum(size_of[part] for part in parts)
            said += ' <span class="part">%s: %.1f KB of the image.</span>' % (
                html.escape(', '.join(parts)), total)
        shown = screen.shown(line)
        if shown:
            said += '<samp>%s</samp>' % html.escape('\n'.join(shown), quote=False)
        number = len(list_of)
        code.append('    <span class="option" data-line="%d" data-places="%s">%s</span>' % (
            number, ';'.join('%d,%d,%d,%d' % place for place in places),
            tree.code(inner)))
        list_of.append('<dt><code>%s</code></dt><dd id="line-%d">%s</dd>' % (
            tree.code(inner.rstrip(',')), number, said))
    if known:
        raise Stale('hello.cpp no longer has ' + ', '.join(known))
    return '\n'.join(code), main.count('\n') + 1, '\n'.join(list_of)


def wordmark(ink):
    """"vtr" in the font of the image's screen (libraries/media/text-grid/font), as SVG."""
    font = screen_reader().load_font()
    path, left = [], 0
    for letter in 'vtr':
        rows = font[ord(letter)][3:13]
        used = [x for x in range(8) if any(row[x] == '#' for row in rows)]
        for y, row in enumerate(rows):
            path += ['M%d %dh1v1h-1z' % (left + x - used[0], y) for x in used if row[x] == '#']
        left += used[-1] - used[0] + 2
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d 10"%s><path d="%s"/></svg>'
            % (left - 1, ink, ''.join(path)), ''.join(path), left - 1)


def icon(sheet):
    """The browser tab's picture, in the theme's colors."""
    fill, ink = (one(r'--%s:(#\w+)' % name, sheet, name)[0] for name in ('accent', 'on-accent'))
    _, path, wide = wordmark('')
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="-4 -%d %d %d"><path fill="%s" '
            'd="M-4 -%dh%dv%dh-%dz"/><path fill="%s" d="%s"/></svg>\n'
            % (wide // 2 - 1, wide + 8, wide + 8, fill, wide // 2 - 1, wide + 8, wide + 8,
               wide + 8, ink, path))


def first_values(hello):
    """What the names in the first page stand for: some of HELLO, those of hello-web's page, and
    its own."""
    return {name: hello[name] for name in ('address', 'repository', 'width', 'height',
                                           'boot_speed', 'request_speed')} | {
        'sample': sample.listing(),
        'seed': seed(),
    }


def seed():
    """The color that the site's theme is made from, as C++ has it."""
    return one(r'theme::from\((0x\w+)\)', (HERE / 'colors.cpp').read_text(), 'the seed')[0]


def values(address):
    """What the names in the page of hello-web stand for."""
    showcase = read('showcases/hello-web.md')
    program, record = read('examples/hello-web/hello.cpp'), read(DOCS + 'README.md')
    screen = Screen(ROOT / DOCS / 'event-log.png')
    groups, block = sizes(showcase)
    app_main, main_lines, explained = options(program, screen, groups)
    image, = one(r'is \*\*([\d,]+) bytes\*\*', block, "the image's size")
    if 'on a live network' not in record:
        raise Stale('the network of the recording (hello-web.html says it asks public servers)')
    boot, requests = one(r'Boot and background convergence play at (\d+)x, driven HTTP at (\d+)x',
                         record, "the recording's speed")
    return routes.values(program) | {
        'address': address, 'repository': REPOSITORY,
        'app_main': app_main, 'main_lines': str(main_lines),
        'all_lines': str(program.count('\n')), 'program': html.escape(program, quote=False),
        'options': explained, 'screen_text': html.escape(screen.text, quote=False),
        'width': str(screen.width), 'height': str(screen.height),
        'recorded': one(r'on (\d{4}-\d\d-\d\d)', record, "the recording's date")[0],
        'boot_speed': boot + '\u00d7', 'request_speed': requests + '\u00d7',
        'image_bytes': image,
        'minimal_bytes': one(r'is \*\*([\d,]+) bytes\*\*\.', block.split('hello_minimal.efi')[1],
                             "the small image's size")[0],
        'measured': one(r'measured on (\d{4}-\d\d-\d\d)', block, "the sizes' date")[0],
        'sizes': size_groups(groups),
    }


def parts():
    """What every page has: the lines of its head, the way to the others, and its end."""
    known = {
        'repository': REPOSITORY, 'wordmark': wordmark(' aria-hidden="true"')[0],
        'license': prose(one(r'\n## License\n\n(.*)', read('README.md'), "the README's license",
                             re.S)[0]),
    }
    text = {name: (HERE / 'page/parts' / (name + '.html')).read_text(encoding='utf-8').rstrip()
            for name in ('head', 'nav', 'footer')}
    return dict(zip(text, fill('\0'.join(text.values()), known).split('\0')))


def pages(address):
    """Each page as (its file, its text)."""
    shared, hello = parts(), values(address)
    for name, known in (('index', first_values(hello)), ('hello-web', hello),
                        ('libraries', lists.libraries()), ('boards', lists.boards()),
                        ('contour', {'repository': REPOSITORY} | song.values())):
        # The way to the others says which page this is.
        here = shared | {'nav': shared['nav'].replace(
            'href="%s.html"' % name, 'href="%s.html" aria-current="page"' % name)}
        if name == 'contour':  # it plays what it has made itself, and nothing else
            here['head'] = here['head'].replace("img-src 'self';",
                                                "img-src 'self'; media-src blob:;")
        page = fill((HERE / 'page' / (name + '.html')).read_text(encoding='utf-8'), known | here)
        check_links(page)
        yield name + '.html', page


def with_way(page):
    """The studio's PAGE as one of the site's: with the way to the others in its header, their
    sheets and picture for the tab, and their color to begin with. The studio stands alone
    elsewhere, so only the site's copy has these; it lies a folder deeper than the others."""
    for place in (STUDIO_ROOT, STUDIO_HEAD, STUDIO_BODY):
        if page.count(place) != 1:
            raise Stale("the studio's page has no single " + place.strip())
    known = parts()
    way = re.sub(r'href="(?!https:)(?:\./)?', 'href="../', known['nav'])
    way = way.replace('href="../theme-studio/"', 'href="./" aria-current="page"')
    links = re.findall(r'<link [^>]*>\n?', known['head'])
    head = ''.join(link.strip() + '\n' for link in links).replace('href="', 'href="../')
    first = 'data-first="seed=%s&amp;third=found"' % seed()[2:].lower()
    return (page.replace(STUDIO_ROOT, STUDIO_ROOT.replace('>', ' %s>' % first))
            .replace(STUDIO_HEAD, head).replace(STUDIO_BODY, '%s%s\n' % (STUDIO_BODY, way)))


def fill(page, known):
    """PAGE with each {{name}} replaced; a name on one side only is refused."""
    names = set(re.findall(r'\{\{(\w+)\}\}', page))
    if names != set(known):
        raise Stale('names of the page and of make_site.py differ: ' +
                    ', '.join(sorted(names ^ set(known))))
    return re.sub(r'\{\{(\w+)\}\}', lambda found: known[found[1]], page)


def check_links(page):
    """Refuses a link to a file of the repository that is not in the tree."""
    for path in re.findall(re.escape(REPOSITORY) + r'/blob/main/([^"#]+)', page):
        if not (ROOT / path).is_file():
            raise Stale('the page links to %s, which is not there' % path)


def make(out, studio, contour, address):
    """The site in OUT, which is emptied first."""
    made, points = list(pages(address)), measured.script()
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    for name, page in made:
        (out / name).write_text(page, encoding='utf-8')
    (out / 'icon.svg').write_text(icon((HERE / 'colors.css').read_text(encoding='utf-8')),
                                  encoding='utf-8')
    for source in (HERE / 'page').iterdir():
        if source.suffix in ('.css', '.js'):
            shutil.copyfile(source, out / source.name)
    for source, name in ((HERE / 'colors.css', 'colors.css'),
                         (ROOT / DOCS / 'event-log.gif', 'screen.gif'),
                         (ROOT / DOCS / 'event-log.png', 'screen.png'),
                         (ROOT / DOCS / 'error-page-fail.html', 'failure.html')):
        shutil.copyfile(source, out / name)
    (out / 'opening.gif').write_bytes(opening.opening((ROOT / DOCS / 'event-log.gif').read_bytes()))
    (out / 'measured.js').write_text(points, encoding='utf-8')
    (out / 'song').mkdir()
    (out / 'song/credits.txt').write_text(song.text(), encoding='utf-8')
    for played in [known['file'] for known in song.credits()]:
        shutil.copyfile(ROOT / song.SONG / played, out / 'song' / played)
    shutil.copytree(contour, out / 'contour')
    shutil.copytree(studio, out / 'theme-studio', ignore=shutil.ignore_patterns('site.css'))
    page = (studio / 'index.html').read_text(encoding='utf-8')
    (out / 'theme-studio/index.html').write_text(with_way(page), encoding='utf-8')


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--out', required=True, type=Path, metavar='DIR')
    parser.add_argument('--studio', required=True, type=Path, metavar='DIR')
    parser.add_argument('--contour', required=True, type=Path, metavar='DIR')
    parser.add_argument('--address', default=ADDRESS, metavar='URL')
    args = parser.parse_args(argv)
    try:
        make(args.out, args.studio, args.contour, args.address)
    except Stale as stale:
        print('make_site.py: %s' % stale)
        return 1
    print(args.out)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
