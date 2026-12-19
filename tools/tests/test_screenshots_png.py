"""tools/screenshots/png.py: reading a screendump and a browser's PNG, cropping, indexed
writing and the optimizer's choice and check, on fixtures. Mutations:
tools/tests/screenshots_mutations.json."""
import importlib.util
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'png.py'
_SPEC = importlib.util.spec_from_file_location('vtr_shots_png', _PATH)
png = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(png)

WHITE, BLACK, RED = b'\xff\xff\xff', b'\x00\x00\x00', b'\xff\x00\x00'


def chunk(kind, body):
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))


def png_bytes(width, height, depth, colour, raw, palette=b'', interlace=0):
    """A PNG of the filtered scanlines RAW, written here rather than by the module."""
    return (png.SIGNATURE +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, depth, colour, 0, 0, interlace))
            + (chunk(b'PLTE', palette) if palette else b'')
            + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


def paeth(a, b, c):
    p = a + b - c
    return min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]


def filtered(kind, line, prior, bpp):
    """LINE with PNG filter KIND applied (the encoder's side, apart from the module's)."""
    out = bytearray()
    for i, value in enumerate(line):
        left = line[i - bpp] if i >= bpp else 0
        upper_left = prior[i - bpp] if i >= bpp else 0
        predictor = [0, left, prior[i], (left + prior[i]) // 2,
                     paeth(left, prior[i], upper_left)][kind]
        out.append((value - predictor) & 0xff)
    return bytes([kind]) + bytes(out)


def pattern(width, height):
    """An RGB picture whose every byte differs from its neighbours."""
    return bytes((x * 37 + y * 101 + c * 59) & 0xff
                 for y in range(height) for x in range(width) for c in range(3))


class Scratch(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def path(self, name):
        return os.path.join(self.dir.name, name)

    def write(self, name, data):
        Path(self.path(name)).write_bytes(data)
        return self.path(name)


class PpmTest(Scratch):
    def test_reads_a_screendump_with_a_comment(self):
        rgb = pattern(3, 2)
        path = self.write('a.ppm', b'P6\n# QEMU\n3 2\n255\n' + rgb)
        self.assertEqual(png.read_ppm(path), (3, 2, rgb))

    def test_refuses_another_format(self):
        path = self.write('a.ppm', b'P5\n3 2\n255\n' + bytes(6))
        with self.assertRaisesRegex(ValueError, 'not a P6'):
            png.read_ppm(path)

    def test_refuses_pixels_cut_short(self):
        path = self.write('a.ppm', b'P6\n3 2\n255\n' + bytes(17))
        with self.assertRaisesRegex(ValueError, '17 bytes of pixels, 3x2 needs 18'):
            png.read_ppm(path)


class ReadPngTest(Scratch):
    def test_each_filter_type_is_undone(self):
        width, height = 5, 5
        rgb = pattern(width, height)
        stride = width * 3
        raw, prior = b'', bytes(stride)
        for y in range(height):
            line = rgb[y * stride:(y + 1) * stride]
            raw += filtered(y, line, prior, 3)  # row y uses filter y: None, Sub, Up, Avg, Paeth
            prior = line
        path = self.write('f.png', png_bytes(width, height, 8, 2, raw))
        self.assertEqual(png.read_png(path), (width, height, rgb))

    def test_paeth_prefers_the_left_pixel_on_a_tie_with_the_upper_left(self):
        # Left 0, up 3, upper-left 2: p = 1, so |p - left| = |p - upper-left| = 1 < 2.
        prior, line = bytes([2, 2, 2, 3, 3, 3]), bytes([0, 0, 0, 9, 9, 9])
        raw = filtered(0, prior, bytes(6), 3) + filtered(4, line, prior, 3)
        path = self.write('p.png', png_bytes(2, 2, 8, 2, raw))
        self.assertEqual(png.read_png(path)[2], prior + line)
        self.assertEqual(raw[-3:], bytes([9, 9, 9]))  # predicted from the left (0)

    def test_an_unknown_filter_is_refused(self):
        path = self.write('f.png', png_bytes(1, 1, 8, 2, b'\x05' + RED))
        with self.assertRaisesRegex(ValueError, 'filter type 5'):
            png.read_png(path)

    def test_alpha_is_dropped(self):
        raw = b'\x00' + RED + b'\x80' + WHITE + b'\xff'
        path = self.write('a.png', png_bytes(2, 1, 8, 6, raw))
        self.assertEqual(png.read_png(path), (2, 1, RED + WHITE))

    def test_grey_is_spread_to_three_channels(self):
        path = self.write('g.png', png_bytes(2, 1, 8, 0, b'\x00\x10\xf0'))
        self.assertEqual(png.read_png(path)[2], b'\x10' * 3 + b'\xf0' * 3)

    def test_a_four_bit_palette_is_unpacked(self):
        # Three pixels: indices 1, 0, 2 packed in the high nibble first.
        raw = b'\x00' + bytes([0x10, 0x20])
        path = self.write('p.png', png_bytes(3, 1, 4, 3, raw, palette=BLACK + RED + WHITE))
        self.assertEqual(png.read_png(path), (3, 1, RED + BLACK + WHITE))

    def test_a_one_bit_grey_row_is_unpacked_and_scaled(self):
        raw = b'\x00' + bytes([0b10100000, 0b10000000])  # nine pixels need two bytes
        path = self.write('b.png', png_bytes(9, 1, 1, 0, raw))
        values = png.read_png(path)[2][0::3]
        self.assertEqual(values, bytes([255, 0, 255, 0, 0, 0, 0, 0, 255]))

    def test_an_index_past_the_palette_is_refused(self):
        path = self.write('p.png', png_bytes(1, 1, 8, 3, b'\x00\x02', palette=BLACK + RED))
        with self.assertRaisesRegex(ValueError, 'past the palette'):
            png.read_png(path)

    def test_sixteen_bits_and_interlace_are_refused(self):
        deep = self.write('d.png', png_bytes(1, 1, 16, 2, b'\x00' + bytes(6)))
        laced = self.write('i.png', png_bytes(1, 1, 8, 2, b'\x00' + RED, interlace=1))
        for path in (deep, laced):
            with self.assertRaisesRegex(ValueError, 'not read here'):
                png.read_png(path)

    def test_refuses_what_is_not_a_png(self):
        path = self.write('x.png', b'GIF89a')
        with self.assertRaisesRegex(ValueError, 'not a PNG'):
            png.read_png(path)


class WritePngTest(Scratch):
    def test_few_colours_are_written_indexed_and_exact(self):
        rgb = (RED + WHITE + BLACK) * 4
        path = self.path('i.png')
        self.assertEqual(png.write_png(path, 4, 3, rgb), 3)
        self.assertEqual(png.read_png(path), (4, 3, rgb))

    def test_256_colours_are_still_indexed(self):
        rgb = b''.join(bytes([v, 0, 0]) for v in range(256))
        self.assertEqual(png.write_png(self.path('i.png'), 16, 16, rgb), 3)
        self.assertEqual(png.read_png(self.path('i.png'))[2], rgb)

    def test_more_than_256_colours_are_rgb(self):
        rgb = b''.join(bytes([v & 0xff, v >> 8, 0]) for v in range(257)) + bytes(3 * 7)
        path = self.path('r.png')
        self.assertEqual(png.write_png(path, 24, 11, rgb), 2)
        self.assertEqual(png.read_png(path), (24, 11, rgb))

    def test_the_palette_is_in_order_of_first_use(self):
        self.assertEqual(list(png.palette_of(WHITE + RED + WHITE + BLACK)),
                         [WHITE, RED, BLACK])


class CropTest(unittest.TestCase):
    @staticmethod
    def picture(width, height, marks):
        rgb = bytearray(WHITE * width * height)
        for x, y in marks:
            rgb[(y * width + x) * 3:(y * width + x) * 3 + 3] = BLACK
        return bytes(rgb)

    def test_the_box_holds_the_content_and_its_margin(self):
        rgb = self.picture(40, 30, [(10, 5), (20, 12)])
        self.assertEqual(png.content_box(40, 30, rgb, 2), (8, 3, 23, 15))

    def test_the_margin_stops_at_the_edges(self):
        rgb = self.picture(10, 10, [(0, 0), (9, 9)])
        self.assertEqual(png.content_box(10, 10, rgb, 4), (0, 0, 10, 10))

    def test_content_in_the_top_left_corner_is_not_the_background(self):
        rgb = self.picture(10, 8, [(0, 0), (1, 1)])
        self.assertEqual(png.content_box(10, 8, rgb, 1), (0, 0, 3, 3))

    def test_one_colour_is_kept_whole(self):
        self.assertEqual(png.content_box(5, 4, WHITE * 20, 2), (0, 0, 5, 4))

    def test_the_background_is_the_bottom_right_pixel(self):
        rgb = bytearray(BLACK * 25)
        rgb[(2 * 5 + 2) * 3:(2 * 5 + 2) * 3 + 3] = RED
        self.assertEqual(png.content_box(5, 5, bytes(rgb), 0), (2, 2, 3, 3))

    def test_crop_takes_the_rows_and_columns_of_the_box(self):
        rgb = pattern(6, 5)
        width, height, out = png.crop(6, 5, rgb, (1, 2, 4, 4))
        self.assertEqual((width, height), (3, 2))
        self.assertEqual(out, rgb[(2 * 6 + 1) * 3:(2 * 6 + 4) * 3] +
                         rgb[(3 * 6 + 1) * 3:(3 * 6 + 4) * 3])


class OptimizerTest(Scratch):
    def test_the_first_found_in_order_is_chosen(self):
        found = {'zopflipng': '/x/zopflipng', 'optipng': '/x/optipng'}
        self.assertEqual(png.find_optimizer(which=found.get, home=lambda d: '/nowhere'),
                         ('zopflipng', '/x/zopflipng'))
        found['oxipng'] = '/x/oxipng'
        self.assertEqual(png.find_optimizer(which=found.get, home=lambda d: '/nowhere')[0],
                         'oxipng')

    def test_a_user_directory_off_path_is_searched(self):
        exe = self.write('optipng', b'#!/bin/sh\n')
        os.chmod(exe, 0o755)
        got = png.find_optimizer(which=lambda name: None, home=lambda d: self.dir.name)
        self.assertEqual(got, ('optipng', exe))

    def test_none_found_is_none(self):
        self.assertIsNone(png.find_optimizer(which=lambda n: None, home=lambda d: '/nowhere'))

    def test_each_command_is_lossless_and_strips_metadata(self):
        commands = {name: make('EXE', 'F') for name, make in png.OPTIMIZERS}
        self.assertEqual(commands['oxipng'],
                         ['EXE', '-q', '-o', 'max', '--zopfli', '--strip', 'all', 'F'])
        self.assertEqual(commands['zopflipng'], ['EXE', '-y', '-m', 'F', 'F'])
        self.assertEqual(commands['optipng'], ['EXE', '-quiet', '-o7', '-strip', 'all', 'F'])
        self.assertEqual([name for name, _ in png.OPTIMIZERS], ['oxipng', 'zopflipng', 'optipng'])

    def fake(self, rewrite, code=0):
        """A run that, as an optimizer would, rewrites the file with REWRITE's picture."""
        def run(command, **_):
            if rewrite is not None:
                png.write_png(command[-1], *rewrite)
            return subprocess.CompletedProcess(command, code, '', 'it broke')
        return run

    def test_the_sizes_before_and_after_are_returned(self):
        path = self.path('a.png')
        png.write_png(path, 2, 1, RED + WHITE)
        before = os.path.getsize(path)
        with open(path, 'ab') as f:
            f.write(b'trailing bytes')  # past IEND: the optimizer drops them
        got = png.optimize(path, ('optipng', 'optipng'), run=self.fake((2, 1, RED + WHITE)))
        self.assertEqual(got, (before + 14, before))

    def test_changed_pixels_are_refused(self):
        path = self.path('a.png')
        png.write_png(path, 2, 1, RED + WHITE)
        with self.assertRaisesRegex(RuntimeError, 'changed the pixels'):
            png.optimize(path, ('oxipng', 'oxipng'), run=self.fake((2, 1, RED + BLACK)))

    def test_balanced_compression_keeps_pixel_verification(self):
        path = self.path('a.png')
        png.write_png(path, 2, 1, RED + WHITE)
        commands = []
        def run(command, **kwargs):
            commands.append(command)
            return self.fake((2, 1, RED + BLACK))(command, **kwargs)
        with self.assertRaisesRegex(RuntimeError, 'changed the pixels'):
            png.optimize(path, ('oxipng', 'EXE'), run=run, fast=True)
        self.assertEqual(commands, [['EXE', '-q', '-o', '2', '--strip', 'all', path]])

    def test_a_failing_optimizer_is_refused(self):
        path = self.path('a.png')
        png.write_png(path, 2, 1, RED + WHITE)
        with self.assertRaisesRegex(RuntimeError, 'oxipng failed on .*: it broke'):
            png.optimize(path, ('oxipng', 'oxipng'), run=self.fake(None, code=1))

    def test_the_optimizer_on_this_machine_keeps_the_pixels(self):
        found = png.find_optimizer()
        if found is None:
            self.skipTest('no PNG optimizer installed')
        path = self.path('a.png')
        rgb = (RED + WHITE + BLACK) * 40
        png.write_png(path, 12, 10, rgb)
        before, after = png.optimize(path, found)
        self.assertLessEqual(after, before)
        self.assertEqual(png.read_png(path), (12, 10, rgb))


if __name__ == '__main__':
    unittest.main()
