#!/usr/bin/env python3
"""Tests of make_site.py. They make the page from this tree, so they fail when a program, a
recording or a document changed in a way that the page does not follow; the refusals run on
texts of their own. Mutations: mutations.json."""
import importlib.util
import re
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('make_site', HERE.parent / 'make_site.py')
make_site = importlib.util.module_from_spec(spec)
spec.loader.exec_module(make_site)
Stale = make_site.Stale


def png(width, height, color, rows, palette=None):
    """A PNG of 8 bits from ROWS, each its filter's number and bytes."""
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack(
            '>I', zlib.crc32(kind + body))
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, color, 0, 0, 0)) +
            (chunk(b'PLTE', palette) if palette else b'') +
            chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))


class FromTheTree(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        studio = Path(cls.folder.name) / 'studio'
        studio.mkdir()
        (studio / 'index.html').write_text('the studio')
        cls.out = Path(cls.folder.name) / 'vtr'
        make_site.make(cls.out, studio, 'https://example.org/vtr/')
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
        self.assertRegex(header, r'<a class="tag" href="#notice">.*AI-written experiment</a>')
        self.assertEqual(self.page.count('id="notice"'), 1)

    def test_the_license_is_the_readmes_words(self):
        text = ' '.join(re.sub(r'<[^>]+>', '', self.page).split())
        self.assertIn('no rights are granted to use, modify or redistribute this work', text)

    def test_the_sizes_are_all_there_and_add_up(self):
        kb = [float(size) for size in re.findall(r'<span>([\d.]+) KB</span>', self.page)]
        total = int(re.search(r'What is in the ([\d,]+) bytes', self.page)[1].replace(',', ''))
        self.assertAlmostEqual(sum(kb), total / 1000, delta=0.1 * len(kb))
        self.assertEqual(kb, sorted(kb, reverse=True))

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

    def test_nothing_is_left_to_fill_in_and_nobody_is_named(self):
        for path in self.out.rglob('*'):
            if path.suffix in ('.html', '.css', '.js', '.svg'):
                text = path.read_text(encoding='utf-8')
                self.assertNotRegex(text, r'\{\{\w+\}\}')
                self.assertNotRegex(text, r'/home/|/Users/|C:\\|[\w.]+@[\w-]+\.\w')

    def test_the_folder_is_emptied_first(self):
        with tempfile.TemporaryDirectory() as folder:
            out, studio = Path(folder) / 'vtr', Path(folder) / 'studio'
            studio.mkdir()
            out.mkdir()
            (out / 'old.html').write_text('old')
            make_site.make(out, studio, '')
            self.assertFalse((out / 'old.html').exists())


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
