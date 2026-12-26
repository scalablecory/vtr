#!/usr/bin/env python3
"""Tests of make_site.py. They make the page from this tree, so they fail when a program, a
recording or a document changed in a way that the page does not follow; the refusals run on
texts of their own. Mutations: mutations.json."""
import html
import importlib.util
import json
import re
import struct
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('make_site', HERE.parent / 'make_site.py')
make_site = importlib.util.module_from_spec(spec)
spec.loader.exec_module(make_site)
Stale = make_site.Stale
song = make_site.song


def png(width, height, color, rows, palette=None):
    """A PNG of 8 bits from ROWS, each its filter's number and bytes."""
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack(
            '>I', zlib.crc32(kind + body))
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, color, 0, 0, 0)) +
            (chunk(b'PLTE', palette) if palette else b'') +
            chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))


def studio_in(folder, page='<header>\n  <h1>Theme studio</h1>\n'):
    """A folder like the studio's, in FOLDER."""
    studio = Path(folder) / 'studio'
    studio.mkdir()
    (studio / 'index.html').write_text(page)
    (studio / 'studio.css').write_text('h1 { margin: 0 }\n')
    return studio


def contour_in(folder):
    """A folder like the one that contour_page_site makes, in FOLDER."""
    contour = Path(folder) / 'made'
    contour.mkdir()
    (contour / 'worker.js').write_text('// it works\n')
    return contour


def finale_rows():
    """{line of hello.cpp: the rows that its protocol has on the recording's last picture}, from
    the traffic that ends the recording (FINALE of tools/screenshots/recording.py)."""
    spec = importlib.util.spec_from_file_location(
        'vtr_recording', make_site.ROOT / 'tools/screenshots/recording.py')
    recording = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(recording)
    protocols = {'h1s': ('web::https{}', '', 'http/1.1', 'HTTP/1.1 TLS'),
                 'h2': ('web::h2{}', '', 'h2', 'HTTP/2'),
                 'h3': ('web::h3{}', 'QUIC ', 'h3', 'HTTP/3')}
    rows = {name: ['TLS %shandshake from CLIENT: handshake, ALPN %s' % (quic, alpn)]
            for name, quic, alpn, _ in protocols.values()}
    done = dict.fromkeys(rows, 0)
    for kind, what in recording.FINALE:
        if kind == 'hold':
            rows['web::h2{}'].append('HTTP CLIENT GET %s HTTP/2: …' % what)
        elif kind in protocols:
            name, _, _, version = protocols[kind]
            for method, path, _, status, _ in what if isinstance(what, list) else [what]:
                rows[name].append('HTTP CLIENT %s %s %s: %s' % (
                    method, path, version, 'threw: 500' if status == 500 else status))
                done[name] += 1
    # The open connection's row; one of QUIC has none.
    for name, version in (('web::https{}', 'HTTP/1.1'), ('web::h2{}', 'HTTP/2')):
        rows[name].append('NET HTTPS client CLIENT: %s · %d request%s…' % (
            version, done[name], '' if done[name] == 1 else 's'))
    return rows


class FromTheTree(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        studio = studio_in(cls.folder.name)
        cls.out = Path(cls.folder.name) / 'vtr'
        make_site.make(cls.out, studio, contour_in(cls.folder.name), 'https://example.org/vtr/')
        cls.page = (cls.out / 'index.html').read_text(encoding='utf-8')

    @classmethod
    def tearDownClass(cls):
        cls.folder.cleanup()

    def test_the_page_has_the_program_whole_and_each_line_of_its_end(self):
        program = (make_site.ROOT / 'examples/hello-web/hello.cpp').read_text(encoding='utf-8')
        code = re.search(r'Show hello.cpp</summary>\s*<pre><code>(.*?)</code>', self.page, re.S)
        self.assertEqual(make_site.html.unescape(code[1]), program)
        end = re.search(r'<pre id="program"><code>(.*?)</code></pre>', self.page, re.S)[1]
        end = make_site.html.unescape(re.sub(r'<[^>]+>', '', end))
        self.assertTrue(program.endswith(end + '\n'))
        self.assertIn('the last %d of %d lines' % (len(end.split('\n')), program.count('\n')),
                      self.page)

    def test_the_disclaimer_is_there_once_and_the_marker_leads_to_it(self):
        text = ' '.join(re.sub(r'<[^>]+>', '', self.page).split())
        for said in ('No human has reviewed the code', "It isn't meant for professional projects"):
            self.assertEqual(text.count(said), 1)
        header = self.page[self.page.index('<header'):self.page.index('</header>')]
        self.assertRegex(header, r'<a class="tag" href="./#notice">.*AI-written experiment</a>')
        self.assertEqual(self.page.count('id="notice"'), 1)

    def test_the_license_is_the_readmes_words(self):
        text = ' '.join(re.sub(r'<[^>]+>', '', self.page).split())
        self.assertIn('no rights are granted to use, modify or redistribute this work', text)

    def test_the_sizes_are_all_there_and_add_up(self):
        total = int(re.search(r'What is in the ([\d,]+) bytes', self.page)[1].replace(',', ''))
        sums = []
        for group in re.findall(r'<details><summary><b>.*?</table>', self.page, re.S):
            kb = [float(size) for size in re.findall(r'<i>([\d.]+) KB</i>', group)]
            self.assertAlmostEqual(sum(kb[1:]), kb[0], delta=0.05 * len(kb) + 0.001)
            sums.append(kb[0])
            parts = re.search(r'<small>(.*?)</small>', group)[1]
            self.assertEqual(', '.join(re.findall(r'<th scope="row">(.*?)</th>', group)), parts)
            # The group's bar is as many pieces as it has parts, on the scale of theirs.
            widths = [float(width) for width in re.findall(r'width="([\d.]+)"', group)]
            self.assertEqual(widths[:len(kb) - 1], widths[len(kb) - 1:])
        self.assertAlmostEqual(sum(sums), total / 1000, delta=0.05 * len(sums) + 0.001)
        self.assertEqual(len(sums), 7)

    def test_the_layers_are_in_the_order_of_the_wire(self):
        names = re.findall(r'<details><summary><b>(.*?)</b>', self.page)
        self.assertEqual(names[:4], ['Network', 'Security', 'HTTP', 'Addresses, names and time'])
        stack = ('Ethernet and IP', 'TCP', 'QUIC', 'TLS', 'HTTP/1.1', 'HTTP/2', 'HTTP/3')
        order = [self.page.index('<th scope="row">%s</th>' % name) for name in stack]
        self.assertEqual(order, sorted(order))

    def test_the_rows_of_a_line_are_where_its_text_is_on_the_screen(self):
        screen = make_site.Screen(make_site.ROOT / make_site.DOCS / 'event-log.png')
        rows = dict(screen.rows)
        quic = next(place for text, place in rows.items() if 'QUIC handshake' in text)
        self.assertEqual(screen.places({'rows': 'QUIC'}), [quic])
        self.assertEqual((quic[0], quic[2:]), (28, (1224, 21)))
        weights = [weight for _, weight in make_site.ZONES]
        zones, _, _ = make_site.screen_reader().zoned_layout(1280, 800, make_site.LANES, weights)
        self.assertEqual(screen.rows[0][1][:2], zones[0][:2])
        self.assertIn('vtr', screen.text.split('\n')[0])
        lanes = [lane[1] for lane in screen.lanes]
        self.assertEqual(len(lanes), 7)
        self.assertEqual(lanes, sorted(lanes))
        self.assertLess(lanes[-1], quic[1])

    def test_each_protocols_line_shows_its_own_rows_and_no_others(self):
        screen = make_site.Screen(make_site.ROOT / make_site.DOCS / 'event-log.png')
        lines = make_site.tomllib.loads((make_site.HERE / 'lines.toml').read_text())
        client = re.search(r'handshake from (\S+):', screen.text)[1]
        for name, wanted in finale_rows().items():
            with self.subTest(name):
                found = [text.replace(client, 'CLIENT') for text, _ in screen.matching(lines[name])]
                self.assertEqual(sorted(found), sorted(wanted))
                self.assertEqual(len(screen.places(lines[name])), len(wanted))  # and no lane
        # HTTP/1.1 without TLS is on the screen, and is no protocol's row above.
        plain = 'HTTP %s GET /items/1 HTTP/1.1: 200' % client
        self.assertIn(plain, dict(screen.rows))

    def test_nothing_is_left_to_fill_in_and_nobody_is_named(self):
        for path in self.out.rglob('*'):
            if path.suffix in ('.html', '.css', '.js', '.svg'):
                text = path.read_text(encoding='utf-8')
                self.assertNotRegex(text, r'\{\{\w+\}\}')
                # The guides' programs have addresses at names that are kept for examples.
                self.assertNotRegex(
                    text, r'/home/|/Users/|C:\\|[\w.]+@(?!example\.|\w+\.example\b)[\w-]+\.\w')

    def test_every_page_has_the_same_way_to_the_others_and_says_which_it_is(self):
        ways, ends = set(), set()
        for name, here in (('index', []), ('libraries', ['libraries']), ('boards', ['boards']),
                           ('contour', ['contour'])):
            page = (self.out / (name + '.html')).read_text(encoding='utf-8')
            way = page[page.index('<nav aria-label="Site">'):page.index('</nav>')]
            self.assertEqual(re.findall(r'href="(\w+)\.html" aria-current="page"', page), here)
            ways.add(way.replace(' aria-current="page"', ''))
            ends.add(page[page.index('<footer>'):page.index('</footer>')])
            self.assertIn("default-src 'none'", page)
        self.assertEqual((len(ways), len(ends)), (1, 1))
        self.assertIn('no rights are granted', ends.pop())

    def test_the_page_of_contour_alone_may_play_and_only_what_it_made(self):
        plays = {path.stem: re.findall(r'media-src [^;]*', path.read_text(encoding='utf-8'))
                 for path in self.out.glob('*.html')}
        self.assertEqual({name: found for name, found in plays.items() if found},
                         {'contour': ['media-src blob:']})
        self.assertEqual((self.out / 'contour/worker.js').read_text(), '// it works\n')

    def test_the_demo_songs_and_their_credits_on_the_page_and_beside_them(self):
        page = (self.out / 'contour.html').read_text(encoding='utf-8')
        beside = (self.out / 'song/credits.txt').read_text(encoding='utf-8').split('\n\n')
        lines = re.findall(r'<p class="credit" ([^>]*)>(.*?)</p>', page, re.S)
        self.assertEqual(['hidden' in told for told, _ in lines], [False, True])
        for known, (told, line), text in zip(song.credits(), lines, beside, strict=True):
            for name in ('title', 'artist', 'album', 'license', 'changes'):
                self.assertIn(html.escape(known[name]), line)
                self.assertIn(known[name], text)
            for name in ('url', 'license_url'):
                self.assertIn('href="%s"' % html.escape(known[name]), line)
                self.assertIn(known[name], text)
            self.assertIn('data-song="song/%s" data-rate="%d"' % (known['file'], known['rate']),
                          told)
            source = make_site.ROOT / song.SONG / known['file']
            self.assertTrue((self.out / 'song' / known['file']).read_bytes()
                            == source.read_bytes())

    def test_the_error_page_is_what_the_image_sent_in_a_frame_without_scripts(self):
        sent = make_site.ROOT / make_site.DOCS / 'error-page-fail.html'
        self.assertTrue((self.out / 'failure.html').read_bytes() == sent.read_bytes())
        self.assertRegex(self.page, r'<iframe src="failure.html" [^>]*\bsandbox title="')

    def test_the_studio_has_a_way_back_in_the_site_alone(self):
        self.assertEqual((self.out / 'theme-studio/index.html').read_text(),
                         '<header>\n  <h1><a href="../">vtr</a> Theme studio</h1>\n')
        self.assertEqual((self.out / 'theme-studio/studio.css').read_text(),
                         'h1 { margin: 0 }\nh1 a { color: inherit }\n')
        source = Path(self.folder.name) / 'studio'
        self.assertNotIn('<a', (source / 'index.html').read_text())
        self.assertNotIn('h1 a', (source / 'studio.css').read_text())
        # The real one has the title that is looked for.
        real = make_site.read('examples/theme-studio/page/index.html')
        self.assertEqual(real.count(make_site.STUDIO_TITLE), 1)

    def test_a_studio_without_its_title(self):
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaisesRegex(Stale, "title in the studio's page"):
                make_site.make(Path(folder) / 'vtr', studio_in(folder, '<h1>Studio</h1>'),
                               contour_in(folder), '')

    def test_the_folder_is_emptied_first(self):
        with tempfile.TemporaryDirectory() as folder:
            out, studio = Path(folder) / 'vtr', studio_in(folder)
            out.mkdir()
            (out / 'old.html').write_text('old')
            make_site.make(out, studio, contour_in(folder), '')
            self.assertFalse((out / 'old.html').exists())


class Measured(unittest.TestCase):
    # 40 points of each step, 3 dB beside the step's 1,000 Hz at the first one, 20 Hz.
    TEXT = '// {8, 20, 1.0}, in words\n' + ''.join(
        '{%d, %g, %.3f},\n' % (step, hz, step + (3 if hz == 20 else 0))
        for step in (1, 2, 4, 8, 16, 32) for hz in [20 * 1.2 ** i for i in range(40)])

    def test_each_step_is_against_its_own_1000_hz(self):
        curves = make_site.measured.curves(self.TEXT)
        self.assertEqual(list(curves), [2, 4, 8, 16, 32])  # and not 1, which the knob lacks
        for points in curves.values():
            self.assertEqual(len(points), 40)
            self.assertEqual(points[0], (20, 3))
            self.assertAlmostEqual(points[-1][1], 0)

    def test_the_level_at_1000_hz_is_on_the_line_between_its_neighbors(self):
        at_1000 = make_site.measured.at_1000
        self.assertAlmostEqual(at_1000([(100, 9), (500, 0), (2000, 4), (4000, 9)]), 2)
        self.assertAlmostEqual(at_1000([(500, 0), (1000, 1), (2000, 4)]), 1)
        with self.assertRaisesRegex(Stale, 'around 1,000 Hz'):
            at_1000([(100, 1), (900, 2)])

    def test_a_step_that_is_missing_or_short(self):
        for text in (self.TEXT.replace('{16,', '{17,'), self.TEXT.replace('{16, 20,', '16')):
            with self.assertRaisesRegex(Stale, 'lacks points of the steps 2, 4, 8, 16, 32'):
                make_site.measured.curves(text)

    def test_the_page_gets_what_contours_test_reads(self):
        text = make_site.read(make_site.measured.POINTS)
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / 'vtr'
            make_site.make(out, studio_in(folder), contour_in(folder), '')
            made = (out / 'measured.js').read_text(encoding='utf-8')
        rows = dict(re.findall(r'^  (\d+): \[\[(.*)\]\],$', made, re.M))
        self.assertEqual({int(step): row.count('], [') + 1 for step, row in rows.items()},
                         {step: len(re.findall(r'^\{%d, ' % step, text, re.M))
                          for step in make_site.measured.STEPS})


class Song(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.at = Path(folder.name) / song.SONG
        self.at.mkdir(parents=True)
        self.known = {name: 'https://example.org/' + name if 'url' in name else name
                      for name in song.KEYS} | {'title': 'Rock & Roll', 'rate': 48000}
        patched = mock.patch.object(song, 'ROOT', Path(folder.name))
        patched.start()
        self.addCleanup(patched.stop)

    def write(self, *songs, size=1):
        (self.at / 'credits.toml').write_text('\n'.join(
            '[[song]]\n' + ''.join('%s = %s\n' % (name, json.dumps(value))
                                   for name, value in known.items()) for known in songs))
        (self.at / 'file').write_bytes(bytes(size))

    def test_the_page_escapes_what_the_text_does_not(self):
        self.write(self.known, self.known, size=song.MOST)
        self.assertIn('>Rock &amp; Roll</a> by artist, ', song.values()['songs'])
        self.assertTrue(song.text().startswith('file\nRock & Roll\nby artist, '))

    def test_one_song_and_three(self):
        for many in (1, 3):
            self.write(*[self.known] * many)
            with self.assertRaisesRegex(Stale, 'has %d songs' % many):
                song.credits()

    def test_a_song_without_a_file_or_something_that_its_licence_asks_for(self):
        with self.assertRaisesRegex(Stale, 'credits.toml is not there'):
            song.credits()
        for change, says in (({'file': 'other'}, 'other is not there'),
                             ({'artist': ' '}, 'says nothing for artist'),
                             ({'more': 'x'}, 'other names than it needs: more')):
            self.write(self.known, self.known | change)
            with self.assertRaisesRegex(Stale, says):
                song.credits()
        self.write(self.known, {name: value for name, value in self.known.items()
                                if name != 'license_url'})
        with self.assertRaisesRegex(Stale, 'other names than it needs: license_url'):
            song.credits()
        self.write(self.known, self.known, size=song.MOST + 1)
        with self.assertRaisesRegex(Stale, 'more than'):
            song.credits()


class Refusals(unittest.TestCase):
    def test_a_name_on_one_side_only(self):
        self.assertEqual(make_site.fill('a {{b}}', {'b': 'c'}), 'a c')
        for page, known in (('{{a}} {{b}}', {'a': ''}), ('{{a}}', {'a': '', 'b': ''})):
            with self.assertRaisesRegex(Stale, 'differ: b'):
                make_site.fill(page, known)

    def test_a_link_to_a_file_that_is_not_there(self):
        there = make_site.REPOSITORY + '/blob/main/'
        make_site.check_links('<a href="%sREADME.md#license">' % there)
        with self.assertRaisesRegex(Stale, 'NO.md'):
            make_site.check_links('<a href="%sREADME.md"><a href="%sNO.md">' % (there, there))

    def test_a_line_without_words_and_words_without_a_line(self):
        screen = make_site.Screen(make_site.ROOT / make_site.DOCS / 'event-log.png')
        program = make_site.read('examples/hello-web/hello.cpp')
        rows, _ = make_site.sizes(make_site.read('showcases/hello-web.md'))
        with self.assertRaisesRegex(Stale, r'nothing for web::new_one\{\}'):
            make_site.options(program.replace('web::h3{}', 'web::new_one{}'), screen, rows)
        with self.assertRaisesRegex(Stale, r'no longer has web::h3\{\}'):
            make_site.options(program.replace('    web::h3{},\n', ''), screen, rows)

    def test_a_screen_without_the_rows(self):
        screen = make_site.Screen(make_site.ROOT / make_site.DOCS / 'event-log.png')
        with self.assertRaisesRegex(Stale, 'GOPHER'):
            screen.places({'rows': 'GOPHER'})

    def test_a_document_without_the_sizes(self):
        with self.assertRaisesRegex(Stale, 'sizes'):
            make_site.sizes('# hello-web\n')

    def test_the_groups_of_a_table_and_a_table_without_them(self):
        def read(*lines):
            return make_site.sizes('## What is in the image\n%s\n<!-- end generated -->' %
                                   '\n'.join(lines))[0]
        group, row = '| **Web** | | **1,002.0 KB** |', '| JSON | the `reader` | 1,002.0 KB |'
        total = '| **Total** | | **1,002.0 KB** |'
        self.assertEqual(read(group, row, total),
                         [('Web', 1002.0, [('JSON', 'the `reader`', 1002.0)])])
        for lines in ((), (row, total), (group, row), (group, total), (total,),
                      (group, row, group, row)):
            with self.subTest(lines), self.assertRaisesRegex(Stale, 'table of sizes'):
                self.assertTrue(read(*lines))

    def test_a_row_of_sizes_that_is_gone(self):
        screen = make_site.Screen(make_site.ROOT / make_site.DOCS / 'event-log.png')
        program = make_site.read('examples/hello-web/hello.cpp')
        with self.assertRaisesRegex(Stale, r'web::tls_identity\{\}: .* no row X\.509'):
            make_site.options(program, screen, [('Web', 1.0, [('JSON', '', 1.0)])])

    def test_the_pieces_of_a_bar(self):
        pieces = re.findall(r'x="([\d.]+)" width="([\d.]+)"', make_site.bar([10, 30, 0.1], 50))
        self.assertEqual(pieces, [('0.00', '19.60'), ('20.00', '59.60'), ('80.00', '0.20')])


class Routes(unittest.TestCase):
    def values(self, *routes):
        return make_site.routes.values(
            '\nitem find(store& db, std::uint32_t id) {}\nitem named(std::string_view id) {}\n'
            'using api = web::routes<\n%s\n>;\n' % ',\n'.join(routes))

    def test_routes_that_two_characters_tell_apart(self):
        # As web_table_steps_test has it of the compiler: "3,4" for each.
        told = make_site.routes.told_apart(['/k/aa', '/k/ab', '/k/ba', '/k/bb'])
        self.assertEqual(told, dict.fromkeys(['/k/aa', '/k/ab', '/k/ba', '/k/bb'], [3, 4]))

    def test_a_comma_and_a_bracket_inside_of_a_string(self):
        page = self.values('web::get<"/ntp", now, web::accepts<"a>,b">>',
                           'web::get<"/ntp", page, web::accepts<"c">>',
                           'web::get<"/i/{id}", find, web::accepts<"d<">>')
        self.assertEqual(page['route_count'], '3')
        self.assertIn('<b>now</b> <small><i>a&gt;,b</i></small>', page['lengths'])
        self.assertIn('<b>find</b> <small>d&lt;</small>', page['lengths'])
        self.assertIn('<li>the whole path matches: <b>a&gt;,b</b> is answered by '
                      '<code>now</code>, <b>c</b> by <code>page</code></li>', page['steps'])

    def test_a_table_that_the_section_cannot_show(self):
        ntp, find = 'web::get<"/ntp", now>, web::post<"/ntp", set>', 'web::get<"/i/{id}", find>'
        self.values(ntp, find)
        for routes, why in (((ntp, find, 'web::socket<"/s", s>'), 'kind of route .*socket'),
                            ((ntp, 'web::get<"/i/{id}", named>'), 'named: a kind of capture'),
                            ((ntp,), 'no route of hello.cpp has a capture'),
                            ((find,), 'no route /ntp'),
                            ((ntp, find, 'web::get<"/ntp", page>', 'web::post<"/ntp", set>'),
                             '/ntp: routes that neither the method nor the type alone'),
                            (('web::get<"/ntp", now>', find), '/ntp has one route')):
            with self.subTest(why), self.assertRaisesRegex(Stale, why):
                self.values(*routes)


class Pictures(unittest.TestCase):
    def read(self, data):
        with tempfile.NamedTemporaryFile(suffix='.png') as f:
            f.write(data)
            f.flush()
            return make_site.pixels(f.name)

    def test_each_filter_of_a_row(self):
        # Two pixels a row; each row comes to (10 20 30) (40 50 60) by its own filter.
        whole = bytes([10, 20, 30, 40, 50, 60])
        rows = [b'\x00' + whole, b'\x01' + bytes([10, 20, 30, 30, 30, 30]), b'\x02' + bytes(6),
                b'\x03' + bytes([5, 10, 15, 15, 15, 15]), b'\x04' + bytes(6)]
        self.assertEqual(self.read(png(2, 5, 2, rows)), (2, 5, whole * 5))

    def test_a_palette(self):
        data = png(3, 1, 3, [b'\x00\x01\x00\x01'], palette=b'abcxyz')
        self.assertEqual(self.read(data), (3, 1, b'xyzabcxyz'))

    def test_what_is_not_read(self):
        for data, why in ((b'GIF89a', 'no PNG'), (png(1, 1, 6, [bytes(5)]), 'not read here')):
            with self.assertRaisesRegex(Stale, why):
                self.read(data)


if __name__ == '__main__':
    unittest.main()
