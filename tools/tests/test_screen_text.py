"""tools/test-runner/screen_text.py: the host's model of a text_grid screen, its rendering and its
comparison with a screendump; a zoned display read back from its pixels. Mutations:
tools/tests/screen_text_mutations.json."""
import importlib.util
from pathlib import Path
import re
import struct
import tempfile
import unittest
import zlib

_PATH = Path(__file__).resolve().parents[1] / 'test-runner' / 'screen_text.py'
_SPEC = importlib.util.spec_from_file_location('vtr_screen_text', _PATH)
st = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(st)

FONT = st.load_font()
WHITE_ON_BLACK = (7, 0)


def text(grid):
    """The grid's cells as strings, a row each."""
    return [''.join(chr(cp) for cp, _, _ in row) for row in grid.cells()]


def ppm(width, height, rgb):
    return b'P6\n# a comment\n%d %d\n255\n' % (width, height) + rgb


class LayoutTest(unittest.TestCase):
    def test_scale_one_below_1280x720(self):
        self.assertEqual(st.layout(1024, 768), (1, 128, 48))

    def test_scale_is_the_smaller_ratio(self):
        self.assertEqual(st.layout(2560, 1440), (2, 160, 45))
        self.assertEqual(st.layout(3840, 1440), (2, 240, 45))

    def test_too_small_has_no_grid(self):
        self.assertIsNone(st.layout(63, 32))
        self.assertIsNone(st.layout(64, 31))
        self.assertEqual(st.layout(64, 32), (1, 8, 2))


class GridTest(unittest.TestCase):
    def test_write_and_end(self):
        g = st.Grid(10, 4, FONT)
        g.write('ab', WHITE_ON_BLACK)
        g.write('c', (1, 0))
        g.end()
        g.write('d', WHITE_ON_BLACK)
        self.assertEqual(text(g), [' ' * 10, 'abc' + ' ' * 7, 'd' + ' ' * 9, ' ' * 10])
        self.assertEqual(g.cells()[1][2], (ord('c'), 1, 0))

    def test_wraps_with_the_indent(self):
        g = st.Grid(8, 4, FONT)
        g.write('0123456789', WHITE_ON_BLACK)
        self.assertEqual(text(g)[1:3], ['01234567', '  89    '])

    def test_writing_exactly_a_row_does_not_wrap(self):
        g = st.Grid(8, 4, FONT)
        g.write('01234567', WHITE_ON_BLACK)
        g.end()
        g.write('x', WHITE_ON_BLACK)
        self.assertEqual(text(g)[1:3], ['01234567', 'x       '])

    def test_scrolls_the_oldest_row_out(self):
        g = st.Grid(8, 3, FONT)
        for word in ('one', 'two', 'three'):
            g.write(word, WHITE_ON_BLACK)
            g.end()
        self.assertEqual(text(g)[1:], ['two     ', 'three   '])

    def test_an_empty_line_is_a_row(self):
        g = st.Grid(8, 4, FONT)
        g.end()
        g.write('a', WHITE_ON_BLACK)
        self.assertEqual(text(g)[1:3], [' ' * 8, 'a' + ' ' * 7])

    def test_newline_in_write_ends_the_line(self):
        g = st.Grid(8, 4, FONT)
        g.write('a\nb', WHITE_ON_BLACK)
        self.assertEqual(text(g)[1:3], ['a' + ' ' * 7, 'b' + ' ' * 7])

    def test_tab_is_a_space_and_controls_and_unknowns_are_replaced(self):
        g = st.Grid(8, 4, FONT)
        g.write('a\tb\x01一', WHITE_ON_BLACK)
        self.assertEqual(text(g)[1][:5], 'a b��')

    def test_status_truncates_and_pads_in_its_colours(self):
        g = st.Grid(8, 4, FONT)
        g.status('status line', (15, 4))
        self.assertEqual(text(g)[0], 'status l')
        g.status('up', (15, 4))
        self.assertEqual(g.cells()[0][7], (0x20, 15, 4))
        self.assertEqual(text(g)[0], 'up      ')


class ReplayTest(unittest.TestCase):
    def test_reads_only_screen_lines(self):
        g = st.Grid(16, 4, FONT)
        n = st.replay('boot\r\nscreen: status 15 4 hello\nscreen: write 2 0 x y\n'
                      'noise screen: end\nscreen: end\r\nscreen: write 1 0 z\n', g)
        self.assertEqual(n, 4)
        self.assertEqual(text(g)[0].rstrip(), 'hello')
        self.assertEqual(text(g)[1:3], ['x y' + ' ' * 13, 'z' + ' ' * 15])
        self.assertEqual(g.cells()[1][0], (ord('x'), 2, 0))
        self.assertEqual(g.cells()[0][0], (ord('h'), 15, 4))


class ConsoleReplayTest(unittest.TestCase):
    def test_sgr_codes_select_the_palette(self):
        self.assertEqual(st.sgr_attribute(0), st.DEFAULT)
        self.assertEqual(st.sgr_attribute(32), (2, 0))
        self.assertEqual(st.sgr_attribute(37), (7, 0))
        self.assertEqual(st.sgr_attribute(91), (9, 0))
        self.assertEqual(st.sgr_attribute(97), (15, 0))
        self.assertEqual(st.sgr_attribute(38), st.DEFAULT)

    def test_draws_log_lines_in_their_colours(self):
        g = st.Grid(40, 5, FONT)
        n = st.replay_console(
            'boot noise\r\n'
            '+1.500 \x1b[37mI\x1b[0m \x1b[32mdhcp\x1b[0m bound\r\n'
            'ready: x\n'
            '12:00:01.250 \x1b[91mE\x1b[0m http \x1b[91mboom\x1b[0m\n'
            '+2.000 W net plain\n'
            '~12:00:01.25 I ntp rtc\n', g)
        self.assertEqual(n, 4)
        self.assertEqual([r.rstrip() for r in text(g)[1:5]],
                         ['+1.500 I dhcp bound', '12:00:01.250 E http boom', '+2.000 W net plain',
                          '~12:00:01.25 I ntp rtc'])
        row = g.cells()[1]
        self.assertEqual(row[0], (ord('+'), 7, 0))
        self.assertEqual(row[7], (ord('I'), 7, 0))
        self.assertEqual(row[9], (ord('d'), 2, 0))
        self.assertEqual(row[14], (ord('b'), 7, 0))
        self.assertEqual(g.cells()[2][20], (ord('b'), 9, 0))
        self.assertEqual(g.cells()[2][15], (ord('h'), 7, 0))

    def test_other_lines_are_not_log_lines(self):
        g = st.Grid(40, 4, FONT)
        self.assertEqual(st.replay_console('+1.5 I x\n1.500 I x\n+1.500 X x\n'
                                           '~12:00:01.250 I x\n~1:00:01.25 I x\n', g), 0)


class StatusReadTest(unittest.TestCase):
    def screen(self, status_attr=st.STATUS):
        g = st.Grid(*st.layout(64, 48)[1:], FONT)
        g.status('up 1', status_attr)
        st.replay_console('+1.000 I net hi\n', g)
        return st.render(g.cells(), 64, 48, 1, FONT)

    def test_reads_the_status_row_back(self):
        self.assertEqual(st.read_row(self.screen(), 64, 1, 0, 8, FONT, st.STATUS), 'up 1    ')

    def test_other_colours_are_not_read(self):
        self.assertIsNone(st.read_row(self.screen((15, 1)), 64, 1, 0, 8, FONT, st.STATUS))

    def check(self, pattern, serial='+1.000 I net hi\n'):
        d = tempfile.mkdtemp()
        p = Path(d) / 's.ppm'
        p.write_bytes(ppm(64, 48, bytes(self.screen())))
        lines = []
        ok = st.check(serial, str(p), FONT, out=lines.append, console=True,
                      status=re.compile(pattern))
        return ok, lines

    def test_console_check_with_a_matching_status_passes(self):
        ok, lines = self.check(r'up \d$')
        self.assertTrue(ok, lines)

    def test_status_not_matching_fails(self):
        ok, lines = self.check(r'up 2$')
        self.assertFalse(ok)
        self.assertTrue(any('the status line' in l for l in lines), lines)

    def test_other_log_text_fails(self):
        ok, _ = self.check(r'up \d$', '+1.000 I net ho\n')
        self.assertFalse(ok)

    def test_log_without_log_lines_fails(self):
        ok, lines = self.check(r'up \d$', 'ready\n')
        self.assertFalse(ok)
        self.assertTrue(any('no log lines' in l for l in lines), lines)


class RenderTest(unittest.TestCase):
    def test_glyph_bits_at_scale(self):
        # 'T' (top row has ink) at scale 2: the top-left 2x2 block is ink or paper by the
        # glyph's first bit.
        cells = [[(ord('T'), 15, 1)] * 8] + [[(0x20, 7, 0)] * 8]
        rgb = st.render(cells, 64 * 2 + 3, 32 * 2 + 1, 2, FONT)
        width = 64 * 2 + 3
        bits = FONT[ord('T')]
        for gy in range(32):
            for gx in range(16):
                ink = bits[gy // 2][gx // 2] == '#'
                at = (gy * width + gx) * 3
                want = st.PALETTE[15] if ink else st.PALETTE[1]
                self.assertEqual(tuple(rgb[at:at + 3]), want, (gx, gy))
        # The margin right of the grid and below it is palette entry 0.
        self.assertEqual(tuple(rgb[(width - 1) * 3:width * 3]), st.PALETTE[0])
        last = 64 * width * 3  # row 64: below the two rows of 32
        self.assertEqual(tuple(rgb[last:last + 3]), st.PALETTE[0])


class CheckTest(unittest.TestCase):
    SERIAL = ('display: 64x48, stride 64\nscreen: status 15 4 hi\n'
              'screen: write 2 0 0123456789\nscreen: end\n')

    def screen(self, serial=SERIAL, width=64, height=48, mutate=None):
        cells = st.Grid(*st.layout(width, height)[1:], FONT)
        st.replay(serial, cells)
        rgb = bytearray(st.render(cells.cells(), width, height, 1, FONT))
        if mutate:
            mutate(rgb)
        d = tempfile.mkdtemp()
        p = Path(d) / 's.ppm'
        p.write_bytes(ppm(width, height, bytes(rgb)))
        return str(p)

    def run_check(self, path, serial=SERIAL):
        lines = []
        ok = st.check(serial, path, FONT, out=lines.append)
        return ok, lines

    def test_matching_screen_passes(self):
        ok, lines = self.run_check(self.screen())
        self.assertTrue(ok, lines)
        self.assertIn('64x48, 8 columns, 3 rows, scale 1, 3 operations', lines[0])

    def test_one_pixel_off_fails_and_names_the_cell(self):
        def poke(rgb):
            at = ((16 + 3) * 64 + 8 * 2 + 1) * 3  # row 1, column 2
            rgb[at] ^= 1
        ok, lines = self.run_check(self.screen(mutate=poke))
        self.assertFalse(ok)
        self.assertTrue(any('row 1 column 2 differs' in l for l in lines), lines)
        self.assertTrue(any('1 cells differ' in l for l in lines), lines)

    def test_margin_difference_fails(self):
        def poke(rgb):
            rgb[-1] ^= 1  # the bottom-right pixel: below the 3 rows of 16
        serial = self.SERIAL.split('\n', 1)[1]  # no display line: the size is the dump's
        ok, lines = self.run_check(self.screen(serial, height=50, mutate=poke), serial)
        self.assertFalse(ok)
        self.assertTrue(any('margins differ' in l for l in lines), lines)

    def test_other_text_fails(self):
        ok, _ = self.run_check(self.screen(), self.SERIAL.replace('0123', '0124'))
        self.assertFalse(ok)

    def test_size_disagreeing_with_the_log_fails(self):
        ok, lines = self.run_check(self.screen(width=72))
        self.assertFalse(ok)
        self.assertTrue(any('the display is 64x48, the screendump 72x48' in l for l in lines))

    def test_log_without_screen_lines_fails(self):
        ok, lines = self.run_check(self.screen(), 'display: 64x48, x\n')
        self.assertFalse(ok)
        self.assertTrue(any('no `screen:` lines' in l for l in lines))

    def test_too_small_screen_fails(self):
        d = tempfile.mkdtemp()
        p = Path(d) / 's.ppm'
        p.write_bytes(ppm(8, 8, bytes(8 * 8 * 3)))
        ok, lines = self.run_check(str(p), 'screen: end\n')
        self.assertFalse(ok)
        self.assertTrue(any('holds no grid' in l for l in lines))


class FilesTest(unittest.TestCase):
    def test_read_ppm_skips_comments(self):
        d = tempfile.mkdtemp()
        p = Path(d) / 'a.ppm'
        p.write_bytes(ppm(2, 1, b'\x01\x02\x03\x04\x05\x06'))
        self.assertEqual(st.read_ppm(p), (2, 1, b'\x01\x02\x03\x04\x05\x06'))

    def test_read_ppm_refuses_other_formats(self):
        d = tempfile.mkdtemp()
        p = Path(d) / 'a.ppm'
        p.write_bytes(b'P5\n2 1\n255\n\x00\x00')
        with self.assertRaises(ValueError):
            st.read_ppm(p)

    def test_png_is_zoomed_rgb(self):
        d = tempfile.mkdtemp()
        p = Path(d) / 'a.png'
        st.write_png(p, 2, 1, b'\x01\x02\x03\x04\x05\x06', zoom=2)
        data = p.read_bytes()
        self.assertEqual(data[:8], b'\x89PNG\r\n\x1a\n')
        w, h, depth, kind = struct.unpack('>IIBB', data[16:26])
        self.assertEqual((w, h, depth, kind), (4, 2, 8, 2))
        idat = data.index(b'IDAT')
        (length,) = struct.unpack('>I', data[idat - 4:idat])
        raw = zlib.decompress(data[idat + 4:idat + 4 + length])
        row = b'\x00' + b'\x01\x02\x03' * 2 + b'\x04\x05\x06' * 2
        self.assertEqual(raw, row * 2)


PAPER, INK = (16, 26, 23), (236, 241, 240)


def canvas(width, height, colour=PAPER):
    return bytearray(bytes(colour) * (width * height))


def put(rgb, width, x, y, colour):
    at = (y * width + x) * 3
    rgb[at:at + 3] = bytes(colour)


def draw_text(rgb, width, x, y, text, scale):
    """TEXT in the font at (X, Y), as zoned_sink draws it: whole cells of ink or paper."""
    for c, ch in enumerate(text):
        bits = FONT[ord(ch)]
        for gy in range(st.GLYPH_H):
            for gx in range(st.GLYPH_W):
                if bits[gy][gx] == '#':
                    for dy in range(scale):
                        for dx in range(scale):
                            put(rgb, width, x + (c * st.GLYPH_W + gx) * scale + dx,
                                y + gy * scale + dy, INK)


class ZonedShapeTest(unittest.TestCase):
    def test_reads_the_hosts_display_line(self):
        serial = 'boot\ndisplay: 1280x800, zoned, scale 1, 7 lanes, zones 9:6:3\nready\n'
        self.assertEqual(st.zoned_shape(serial), (1280, 800, 1, 7, [9, 6, 3]))

    def test_a_zone_after_a_bar_sits_beside_the_one_before(self):
        serial = 'display: 1280x800, zoned, scale 1, 7 lanes, zones 9:9|1\n'
        self.assertEqual(st.zoned_shape(serial), (1280, 800, 1, 7, [9, 9, 0]))
        self.assertEqual(st.parse_weights('4|2:3'), [4, 0, 3])

    def test_a_text_grid_display_is_not_zoned(self):
        self.assertIsNone(st.zoned_shape('display: 1280x800, 160x50 cells, scale 1\n'))


class ZonedLayoutTest(unittest.TestCase):
    def test_zones_share_the_height_by_weight_and_stay_inside(self):
        zones, scale, row_h = st.zoned_layout(1280, 800, 7, [9, 6, 3])
        self.assertEqual((scale, row_h, len(zones)), (1, 21, 3))
        rows = [z[3] for z in zones]
        self.assertTrue(rows[0] > rows[1] > rows[2] > 0, rows)
        for left, top, width, count in zones:
            self.assertEqual((left, width), (28, 1280 - 56))
            self.assertLessEqual(top + count * row_h, 800 - 14)
        # Each zone's rows end above the next zone's start.
        for (_, top, _, count), (_, after, _, _) in zip(zones, zones[1:]):
            self.assertLess(top + count * row_h, after)

    def test_zones_beside_one_another_split_their_rows_width(self):
        zones, _, row_h = st.zoned_layout(1280, 800, 7, [9, 9, 0])
        self.assertEqual(len(zones), 3)
        (_, web_top, web_w, _), net, time = zones
        self.assertEqual(web_w, 1280 - 56)
        # Network and Time: one row's height, its width less the gap between them, halved.
        self.assertEqual((net[1], net[3]), (time[1], time[3]))
        self.assertEqual((net[0], net[2]), (28, (1240 - 10) // 2 - 16))
        self.assertEqual((time[0], time[2]), (20 + (1240 - 10) // 2 + 10 + 8,
                                              1240 - (1240 - 10) // 2 - 10 - 16))
        self.assertGreater(net[1], web_top)
        # Two rows of zones split the height as zones 9 and 9 would.
        self.assertEqual([z[3] for z in zones[:2]],
                         [z[3] for z in st.zoned_layout(1280, 800, 7, [9, 9])[0]])

    def test_zones_beside_one_another_stack_on_a_narrow_screen(self):
        # Under BESIDE_MIN_WIDTH: the second row's zones split its height, each at the full
        # width (canvas_zoned_test's "zones beside one another" case: 10, 3 and 3 rows).
        zones, _, _ = st.zoned_layout(1024, 768, 6, [9, 9, 0])
        self.assertEqual([z[3] for z in zones], [10, 3, 3])
        self.assertEqual([z[2] for z in zones], [1024 - 56] * 3)
        self.assertEqual(zones[1][0], zones[2][0])
        self.assertGreater(zones[2][1], zones[1][1])

    def test_side_by_side_the_code_is_in_the_last_zones_corner(self):
        # 1280x800, four lanes: Time's area at x 645, 615 wide, from 494, 292 high; its body
        # from 653 to 1252 across and 524 to 778 down, the corner at its bottom right.
        bodies, scale, corner = st.zoned_places(1280, 800, 4, [9, 9, 0], code=160)
        self.assertEqual(corner, (1092, 778 - 152, 160, 152, True, True))
        self.assertEqual(bodies[2], (653, 524, 599, 254))
        self.assertEqual(bodies[1][2], 615 - 16)  # Network keeps its width
        self.assertIsNone(st.zoned_places(1280, 800, 4, [9, 9, 0])[2])
        # Time's 12 rows from 526, 21 high: rows 0 to 3 end by 610, above the corner's top
        # (626), and keep the body's width; row 4 (610 to 631) and those under it overlap the
        # corner and stop at its left edge. Network's rows, beside the corner's band, do not.
        rows = st.zoned_layout(1280, 800, 4, [9, 9, 0], code=160)[0]
        self.assertEqual([r[3] for r in rows], [12, 12, 12])
        left, top, w, _ = rows[2]
        widths = [st.row_width(corner, left, top + r * 21, w, 21) for r in range(12)]
        self.assertEqual(widths, [599] * 4 + [1092 - 653] * 8)
        self.assertEqual(st.row_width(corner, rows[1][0], top + 11 * 21, rows[1][2], 21),
                         rows[1][2])
        self.assertEqual(st.row_width(None, left, top + 11 * 21, w, 21), w)

    def test_stacked_the_code_is_a_column_beside_the_last_rows_zones(self):
        # 800x600: the second row 192 high from 394, from x 20 to 780; its zones stop short.
        bodies, _, corner = st.zoned_places(800, 600, 4, [9, 9, 0], code=160)
        self.assertEqual(corner, (620, 586 - 152, 160, 152, True, False))
        self.assertEqual([b[2] for b in bodies], [760 - 16, 600 - 16, 600 - 16])
        # 640x400: a second row of 92, too short: the caption alone at its foot.
        _, _, corner = st.zoned_places(640, 400, 4, [9, 9, 0], code=160)
        self.assertEqual(corner, (460, 386 - 16, 160, 16, False, False))
        # 800x520 holds the code (a row of 152), 800x519 does not.
        self.assertTrue(st.zoned_places(800, 520, 4, [9, 9, 0], code=160)[2][4])
        self.assertFalse(st.zoned_places(800, 519, 4, [9, 9, 0], code=160)[2][4])

    def test_the_scale_is_the_smaller_ratio(self):
        self.assertEqual(st.zoned_layout(2560, 1440, 7, [1])[1], 2)
        self.assertEqual(st.zoned_layout(2560, 800, 7, [1])[1], 1)
        self.assertEqual(st.zoned_layout(640, 400, 7, [1])[1], 1)

    def test_rows_stop_at_a_zones_slots(self):
        zones, _, _ = st.zoned_layout(1280, 4000, 1, [1])
        self.assertEqual(zones[0][3], st.ZONE_LINES)

    def test_the_distances_are_read_from_the_canvas_header(self):
        # Each `inline constexpr std::int32_t` line of a header, by name; others are not.
        with tempfile.TemporaryDirectory() as tmp:
            header = Path(tmp) / 'zoned_layout.hpp'
            header.write_text('// margin = 3;\n'
                              'inline constexpr std::int32_t margin = 20;\n'
                              'inline constexpr std::int32_t row_height = 21;\n'
                              'constexpr int other = 5;\n')
            self.assertEqual(st.load_layout(header), {'margin': 20, 'row_height': 21})
        # The tree's header gives every distance zoned_layout and the readers use.
        layout = st.load_layout()
        for name in ('scale_width', 'status_height', 'caption_top', 'caption_height',
                     'caption_gap', 'lane_pitch', 'waterfall_foot', 'margin', 'lane_names',
                     'lane_counts', 'zones_top', 'zones_bottom', 'zone_gap', 'zone_header_top',
                     'zone_header_height', 'zone_inset', 'row_height', 'mark_box'):
            self.assertIn(name, layout)
        self.assertEqual(st.LANE_TOP, 78)  # canvas_zoned_test's lanes_top at scale 1
        self.assertEqual(st.TRACK_LEFT, 74)  # and its track_left


class WaterfallReadTest(unittest.TestCase):
    """read_waterfall on a 1280x800 screen at scale 1, its lanes drawn by hand at
    draw_lane's places: the lanes from y 78, a lane of pitch P its track from x 74 to 1196,
    3 below the lane's top and P - 10 high, the now mark in its last 2 columns; the next lane
    P below. A track's colour is near the ground's (as the theme's are): only the mark tells
    them apart."""
    W, H, LEFT, RIGHT = 1280, 800, 74, 1196
    TRACK = (24, 30, 40)
    MARK = (126, 133, 131)

    def screen(self, pitches):
        rgb, self.tops, top = canvas(self.W, self.H), [], 78
        for pitch in pitches:
            self.tops.append(top + 3)
            for y in range(top + 3, top + pitch - 7):
                for x in range(self.LEFT, self.RIGHT):
                    put(rgb, self.W, x, y, self.MARK if x >= self.RIGHT - 2 else self.TRACK)
            top += pitch
        return rgb

    def bar(self, rgb, lane, left, width, rows):
        for y in rows:
            for x in range(left, left + width):
                put(rgb, self.W, x, self.tops[lane] + y, INK)

    def test_one_sub_row_of_bars(self):
        rgb = self.screen([24, 24])
        self.bar(rgb, 0, 300, 8, range(2, 12))
        self.bar(rgb, 0, 500, 200, range(2, 12))
        self.assertEqual(st.read_waterfall(rgb, self.W, self.H, 2),
                         [{'bars': [2], 'more': 0, 'height': 14},
                          {'bars': [], 'more': 0, 'height': 14}])

    def test_sub_rows_are_bands_with_their_own_bars(self):
        rgb = self.screen([24])
        self.bar(rgb, 0, 300, 400, range(1, 4))  # three sub-rows of 3 rows, a row apart
        self.bar(rgb, 0, 320, 8, range(5, 8))
        self.bar(rgb, 0, 360, 8, range(5, 8))
        self.bar(rgb, 0, 340, 50, range(9, 12))
        self.assertEqual(st.read_waterfall(rgb, self.W, self.H, 1),
                         [{'bars': [1, 2, 1], 'more': 0, 'height': 14}])

    def test_lanes_of_other_heights_are_found_where_they_are(self):
        # An idle lane (pitch 18), one grown to three sub-rows of 10 (44), three idle ones:
        # inside five lanes' usual 120 pixels, as draw_waterfall keeps them.
        rgb = self.screen([18, 44, 18, 18, 18])
        for row, left in ((1, 300), (12, 320), (23, 340)):
            self.bar(rgb, 1, left, 30, range(row, row + 10))
        self.bar(rgb, 1, 600, 8, range(1, 11))
        idle = {'bars': [], 'more': 0, 'height': 8}
        self.assertEqual(st.read_waterfall(rgb, self.W, self.H, 5),
                         [idle, {'bars': [2, 1, 1], 'more': 0, 'height': 34}, idle, idle, idle])

    def test_the_badge_counts_the_bars_with_no_sub_row(self):
        for count, pitch in (('+3', 24), ('+12', 24), ('+5', 44)):
            rgb = self.screen([pitch, 18, 18, 18, 18])
            self.bar(rgb, 0, 300, 400, range(1, 4))
            text_left = self.RIGHT - 8 - 8 * len(count)
            row_h = pitch - 4
            for y in range(78, 78 + row_h):
                for x in range(text_left - 2, self.RIGHT - 6):
                    put(rgb, self.W, x, y, self.TRACK)
            draw_text(rgb, self.W, text_left, 78 + (row_h - 16) // 2, count, 1)
            self.assertEqual(st.read_waterfall(rgb, self.W, self.H, 5)[0],
                             {'bars': [1], 'more': int(count[1:]), 'height': pitch - 10})

    def test_lanes_print_a_line_each(self):
        self.assertEqual(st.waterfall_text([{'bars': [1, 2], 'more': 3},
                                            {'bars': [], 'more': 0}]),
                         'lane 0: 1 2 +3\nlane 1: -')


# "http://10.0.2.15" as qr::encode<2>(url, {.min_version = 2}) draws it: version 2, level M,
# mask 0 (libzbar reads it so too).
SCAN_SYMBOL = [
    '#######.......#...#######', '#.....#.#..###....#.....#', '#.###.#..#.#...#..#.###.#',
    '#.###.#..##.##....#.###.#', '#.###.#.#.#.##..#.#.###.#', '#.....#....#..###.#.....#',
    '#######.#.#.#.#.#.#######', '.........##.#..##........', '#.#.#.#..##.#.......#..#.',
    '.#.##...#....#...###....#', '.##...#..##.#.#..#..#.###', '#...##..###..###.###...#.',
    '.#.####.##.#..#...##.#.##', '....#..##.##..#...##.#..#', '#.#...#.#....#..#.###.###',
    '.##..#.#...#....##.#.#.#.', '#..##.#.##..#..#######...', '........#.####.##...#####',
    '#######..#.##.###.#.#..##', '#.....#..#..#####...##.#.', '#.###.#.##.#..#.#####...#',
    '#.###.#...##..####..#.#..', '#.###.#.#.#..#..#...##..#', '#.....#....#....#.#.##.#.',
    '#######.##..#...#..#...##',
]
# "http://[fd00::5054:ff:fe12:3456]/" as the UEFI host encodes an IPv6 address's code
# (qr::encode<3>(url, {.level = ecc::low, .min_version = 3})): version 3, level L.
SCAN_SYMBOL6 = [
    '#######...#...#...##..#######', '#.....#..#...#....##..#.....#',
    '#.###.#.#..#...#..###.#.###.#', '#.###.#..#..##..#.#.#.#.###.#',
    '#.###.#..#..##..#.###.#.###.#', '#.....#...###.######..#.....#',
    '#######.#.#.#.#.#.#.#.#######', '........#..#...#.##.#........',
    '###.#####...#...###.###...#..', '####.#.###.###.####.#.##.#..#',
    '.###.##.#.###.###.#.#...#.###', '##...#...##.###.###.####.#.#.',
    '#####.#.#.##..#####.#.##.#.##', '###..#.#..##..##.##.#.##.##.#',
    '###...#..#...#...##.#...#..##', '#..#....##.#....##...###.#.#.',
    '.######.#.#.#..#####..##...##', '...#.#..#..###....#...##..#.#',
    '#.##..#.#.###.#..##.###.##.##', '.##.##....#.######.##....#.#.',
    '#....###.#.#..##.##.#####....', '........##.#..#####.#...#.###',
    '#######.#....#..#####.#.##.##', '#.....#.####....#####...#....',
    '#.###.#.###.#....##.#######.#', '#.###.#..#####...##..#.######',
    '#.###.#.#..##.#....###.###..#', '#.....#.###.######..##.##..#.',
    '#######.####..#..##.#.###..##',
]


def scan_modules(rows=SCAN_SYMBOL):
    return [[c == '#' for c in row] for row in rows]


class ScanCodeReadTest(unittest.TestCase):
    """read_code on a 1280x720 screen (scale 1) or twice that, four lanes and the zones
    9, 9 and one beside, the corner drawn as draw_code draws it: at the bottom right of the
    Time zone's body (from 1092 to 1252 across, 546 to 698 down at scale 1), the square of
    33 modules of 4 pixels (the quiet zone's 4 around 25), light, at its top right, the dark
    modules in the ground's colour; the caption 4 under it, centred on it within the
    corner."""

    def screen(self, modules, caption, scale=1):
        # A version 3 symbol's corner, 16 taller, from 530 at scale 1.
        size = len(modules) if modules is not None else 25
        width, height = 1280 * scale, 720 * scale
        rgb = canvas(width, height)
        module, whole = 4 * scale, (size + 8) * 4 * scale
        right, top = 1252 * scale, 698 * scale - whole - 20 * scale
        left = right - whole
        if modules is not None:
            for y in range(top, top + whole):
                for x in range(left, left + whole):
                    my, mx = (y - top) // module - 4, (x - left) // module - 4
                    dark = 0 <= mx < size and 0 <= my < size and modules[my][mx]
                    put(rgb, width, x, y, PAPER if dark else INK)
        span = len(caption) * 8 * scale
        caption_x = min(right - span, left + (whole - span) // 2)
        draw_text(rgb, width, caption_x, top + whole + 4 * scale, caption, scale)
        return rgb, width, height

    def read(self, rgb, w, h):
        return st.read_code(rgb, w, h, 160, 4, [9, 9, 0])

    def test_a_code_reads_back_as_its_text_and_its_caption(self):
        for scale in (1, 2):
            rgb, w, h = self.screen(scan_modules(), 'vtr.local', scale)
            self.assertEqual(self.read(rgb, w, h), ('http://10.0.2.15', 'vtr.local'))

    def test_a_caption_of_another_length_reads_whole(self):
        for caption in ('vtr-2.local', 'v', 'a-much-longer.lo', 'a-caption-of-20-cell'):
            rgb, w, h = self.screen(scan_modules(), caption)
            self.assertEqual(self.read(rgb, w, h)[1], caption)

    def test_a_corner_without_a_square_holds_no_code(self):
        rgb, w, h = self.screen(None, 'vtr.local')
        self.assertEqual(self.read(rgb, w, h), (None, 'vtr.local'))

    def test_a_corner_too_short_for_the_code_reads_its_caption_alone(self):
        # 640x400: the corner from 460 to 620, its caption's row from 370.
        rgb = canvas(640, 400)
        span = len('vtr.local') * 8
        draw_text(rgb, 640, min(620 - span, 488 + (132 - span) // 2), 370, 'vtr.local', 1)
        self.assertEqual(st.read_code(rgb, 640, 400, 160, 4, [9, 9, 0]), (None, 'vtr.local'))

    def test_a_flipped_data_module_reads_as_other_text_or_none(self):
        modules = scan_modules()
        modules[12][20] = not modules[12][20]  # a data module of the first codewords
        rgb, w, h = self.screen(modules, 'vtr.local')
        self.assertNotEqual(self.read(rgb, w, h)[0], 'http://10.0.2.15')

    def test_a_format_copy_that_differs_is_unreadable(self):
        modules = scan_modules()
        modules[0][8] = not modules[0][8]  # bit 0 of the first copy only
        body, why = st.decode_qr(modules)
        self.assertIsNone(body)
        self.assertIn('format copies differ', why)

    def test_format_bits_that_are_no_code_word_are_unreadable(self):
        modules = scan_modules()
        for x, y in (st._format_place(25)[0][0], st._format_place(25)[1][0]):
            modules[y][x] = not modules[y][x]  # bit 0 in both copies
        body, why = st.decode_qr(modules)
        self.assertIsNone(body)
        self.assertIn('no code word', why)

    def test_the_level_and_mask_come_from_the_format(self):
        self.assertEqual(st.decode_qr(scan_modules()), (b'http://10.0.2.15', 'M'))
        # Mask 1 read in place of mask 0: both copies rewritten to M, mask 1, a valid word.
        modules = scan_modules()
        word = st._bch_format(0b00001) ^ st.FORMAT_XOR
        for place in st._format_place(25):
            for k, (x, y) in enumerate(place):
                modules[y][x] = bool(word >> k & 1)
        self.assertIsNone(st.decode_qr(modules)[0])

    def test_an_ipv6_code_of_version_3_reads_back_in_its_grown_corner(self):
        for scale in (1, 2):
            rgb, w, h = self.screen(scan_modules(SCAN_SYMBOL6), 'vtr.local', scale)
            self.assertEqual(self.read(rgb, w, h),
                             ('http://[fd00::5054:ff:fe12:3456]/', 'vtr.local'))
        self.assertEqual(st.decode_qr(scan_modules(SCAN_SYMBOL6)),
                         (b'http://[fd00::5054:ff:fe12:3456]/', 'L'))

    def test_a_version_3_data_module_flipped_reads_as_other_text_or_none(self):
        modules = scan_modules(SCAN_SYMBOL6)
        modules[16][24] = not modules[16][24]  # a data module beside the alignment pattern
        self.assertNotEqual(st.decode_qr(modules)[0], b'http://[fd00::5054:ff:fe12:3456]/')

    def test_version_3_at_q_in_two_blocks_is_not_read(self):
        modules = scan_modules(SCAN_SYMBOL6)
        word = st._bch_format(0b11000) ^ st.FORMAT_XOR  # Q, mask 0
        for place in st._format_place(29):
            for k, (x, y) in enumerate(place):
                modules[y][x] = bool(word >> k & 1)
        body, why = st.decode_qr(modules)
        self.assertIsNone(body)
        self.assertIn('two blocks', why)

    def test_only_versions_1_to_3_are_read(self):
        body, why = st.decode_qr([[False] * 33 for _ in range(33)])
        self.assertIsNone(body)
        self.assertIn('not version 1, 2 or 3', why)

    def test_the_display_line_names_the_corners_width(self):
        serial = 'display: 1280x720, zoned, scale 1, 7 lanes, zones 9:9|3, code 160\n'
        self.assertEqual(st.zoned_shape(serial), (1280, 720, 1, 7, [9, 9, 0]))
        self.assertEqual(st.zoned_code(serial), 160)
        self.assertEqual(st.zoned_code('display: 1280x720, zoned, scale 1, 7 lanes, '
                                       'zones 9:9|3\n'), 0)

    def test_the_tracks_run_to_the_margin_less_the_live_counts(self):
        # The code is in the zones: a track to 1196 reads, one that ends 160 short does not.
        for right, found in ((1196, [{'bars': [1], 'more': 0, 'height': 14}]), (1036, [])):
            rgb, width = canvas(1280, 800), 1280
            for y in range(81, 95):
                for x in range(74, right):
                    put(rgb, width, x, y, (126, 133, 131) if x >= right - 2 else (24, 30, 40))
            for y in range(83, 93):
                for x in range(300, 320):
                    put(rgb, width, x, y, INK)
            self.assertEqual(st.read_waterfall(rgb, width, 800, 1), found)


class ZonedReadTest(unittest.TestCase):
    SHAPES = {tuple(rows): cp for cp, rows in FONT.items()}

    def test_reads_text_back_at_scale(self):
        for scale in (1, 2):
            rgb = canvas(200, 40)
            draw_text(rgb, 200, 3, 2, 'GET /', scale)
            self.assertEqual(st.read_text(rgb, 200, 3, 2, 8, scale, self.SHAPES, PAPER),
                             'GET /')

    def test_a_cell_of_no_glyph_is_the_replacement(self):
        rgb = canvas(40, 20)
        for y in range(16):
            put(rgb, 40, 0, y, INK)
        self.assertEqual(st.read_text(rgb, 40, 0, 0, 1, 1, self.SHAPES, PAPER), '\ufffd')

    def mark(self, ink, box=14):
        rgb = canvas(box, box)
        for fx, fy in ink:
            put(rgb, box, int(fx * box), int(fy * box), INK)
        return st.read_mark(rgb, box, 0, 0, box, PAPER)

    def test_each_mark_reads_as_its_state(self):
        for state, ink, _ in st.MARKS:
            self.assertEqual(self.mark(ink), state)

    def test_no_mark_is_unknown(self):
        self.assertEqual(self.mark([]), 'unknown')

    def test_a_narrow_zone_has_the_narrow_state_and_an_event_label_runs_on(self):
        # The Time zone beside Network on 1280x800: under NARROW_ROW_WIDTH, so draw_row gives
        # it no start time and a state of 24 glyphs; an event's label runs on to the
        # duration's column.
        weights = [9, 9, 0]
        zones, _, row_h = st.zoned_layout(1280, 800, 7, weights)
        left, top, w, rows = zones[2]
        self.assertLess(w, st.NARROW_ROW_WIDTH)
        rgb = canvas(1280, 800)
        x = left + 4 + 14 + 10
        label_x = x + 5 * 8 + 10
        state_left = left + w - 4 - 8 * 8 - 10 - 24 * 8
        done_y, event_y = top + (rows - 2) * row_h, top + (rows - 1) * row_h
        for y0, label in ((done_y, 'query time.local'),
                          (event_y, 'ensemble acquired: 2 sources, offset 45.713 us')):
            draw_text(rgb, 1280, x, y0 + 2, 'NTP', 1)
            draw_text(rgb, 1280, label_x, y0 + 2, label, 1)
        draw_text(rgb, 1280, state_left, done_y + 2, 'offset 45 us, delay 1 ms', 1)  # 24
        for fx, fy in st.MARKS[1][1]:  # the done line's check
            put(rgb, 1280, left + 4 + int(fx * 14), done_y + 3 + int(fy * 14), INK)
        put(rgb, 1280, left + 4 + 7, event_y + 3 + 7, INK)  # the event's dot
        shown = st.read_zones(bytes(rgb), 1280, 800, 7, weights, FONT)[2]
        done, event = shown[-2], shown[-1]
        self.assertEqual((done['state'], done['start'], done['category'], done['label'],
                          done['words']),
                         ('done', '', 'NTP', 'query time.local', 'offset 45 us, delay 1 ms'))
        self.assertEqual((event['state'], event['label'], event['words']),
                         ('event', 'ensemble acquired: 2 sources, offset 45.713 us', ''))

    def test_a_whole_row_of_an_800_wide_screen_has_the_short_start_and_narrow_state(self):
        # The Web zone on 800x600: between NARROW_ROW_WIDTH and SHORT_START_WIDTH, so
        # draw_row gives it the start to the second in 9 glyphs and a state of 24.
        weights = [9, 9, 0]
        zones, _, row_h = st.zoned_layout(800, 600, 7, weights)
        left, top, w, rows = zones[0]
        self.assertTrue(st.NARROW_ROW_WIDTH <= w < st.SHORT_START_WIDTH)
        rgb = canvas(800, 600)
        x = left + 4 + 14 + 10
        category_x = x + 9 * 8 + 10
        label_x = category_x + 5 * 8 + 10
        state_left = left + w - 4 - 8 * 8 - 10 - 24 * 8
        y0 = top + (rows - 1) * row_h
        label = '192.168.100.1 GET /a-path HTTP/1.1 ok'  # 37 of its 38 cells
        draw_text(rgb, 800, x, y0 + 2, '~08:07:14', 1)
        draw_text(rgb, 800, category_x, y0 + 2, 'HTTP', 1)
        draw_text(rgb, 800, label_x, y0 + 2, label, 1)
        draw_text(rgb, 800, state_left, y0 + 2, '200, 1 kB in a long state', 1)  # 25: cut
        for fx, fy in st.MARKS[1][1]:  # a check: done
            put(rgb, 800, left + 4 + int(fx * 14), y0 + 3 + int(fy * 14), INK)
        row = st.read_zones(bytes(rgb), 800, 600, 7, weights, FONT)[0][-1]
        self.assertEqual((row['state'], row['start'], row['category'], row['label'],
                          row['words']),
                         ('done', '~08:07:14', 'HTTP', label, '200, 1 kB in a long stat'))

    def test_rows_print_as_the_example_prints_them(self):
        row = {'state': 'done', 'start': '+1.0', 'category': 'HTTP', 'label': 'GET /',
               'words': '200', 'took': '3 ms'}
        live = dict(row, state='live', words='fetching\u2026')
        bare = dict(row, state='event', words='')
        self.assertEqual(st.zones_text([[row, None, live], [bare]], ['Web', 'Net']),
                         'Web\n  v HTTP   GET /: 200\n  o HTTP   GET /: fetching\n'
                         'Net\n  . HTTP   GET /')

    def test_a_row_in_the_chain_has_its_strip_and_prints_a_bar(self):
        # Two done rows of the Web zone on 1280x800, the lower with draw_row's chain strip
        # (chain_strip wide at the row's left edge, 3 in from its top and bottom).
        weights = [9, 9, 0]
        zones, _, row_h = st.zoned_layout(1280, 800, 7, weights)
        left, top, _, rows = zones[0]
        rgb = canvas(1280, 800)
        x = left + 4 + 14 + 10 + 12 * 8 + 10
        for r in (rows - 2, rows - 1):
            y0 = top + r * row_h
            draw_text(rgb, 1280, x, y0 + 2, 'HTTP', 1)
            draw_text(rgb, 1280, x + 5 * 8 + 10, y0 + 2, 'GET /', 1)
            for fx, fy in st.MARKS[1][1]:
                put(rgb, 1280, left + 4 + int(fx * 14), y0 + 3 + int(fy * 14), INK)
        y0 = top + (rows - 1) * row_h
        for y in range(y0 + 3, y0 + row_h - 3):
            for dx in range(st.L['chain_strip']):
                put(rgb, 1280, left + dx, y, (122, 174, 255))
        shown = st.read_zones(bytes(rgb), 1280, 800, 7, weights, FONT)[0]
        self.assertEqual([row['chain'] for row in shown[-2:]], [False, True])
        self.assertEqual(st.zones_text([shown[-2:]], ['Web']),
                         'Web\n  v HTTP   GET /\n| v HTTP   GET /')

    def test_a_visitors_row_has_you_at_its_label_columns_end_and_prints_it(self):
        # Three done rows of the Web zone on 1280x800: one with " you" in the label column's
        # last cells (draw_row's you_glyphs), one whose label ends in " you" short of them,
        # and one whose label fills the column and ends in "you" with no space before.
        weights = [9, 9, 0]
        zones, _, row_h = st.zoned_layout(1280, 800, 7, weights)
        left, top, w, rows = zones[0]
        rgb = canvas(1280, 800)
        x = left + 4 + 14 + 10 + 12 * 8 + 10
        label_x = x + 5 * 8 + 10
        cells = (left + w - 4 - 8 * 8 - 10 - 28 * 8 - 10 - label_x) // 8
        labels = ('GET /?you=k3x9'.ljust(cells - 4) + ' you', 'GET / thank you',
                  ('GET /' + 'a' * cells)[:cells - 3] + 'you')
        for r, label in zip(range(rows - 3, rows), labels):
            y0 = top + r * row_h
            draw_text(rgb, 1280, x, y0 + 2, 'HTTP', 1)
            draw_text(rgb, 1280, label_x, y0 + 2, label, 1)
            for fx, fy in st.MARKS[1][1]:
                put(rgb, 1280, left + 4 + int(fx * 14), y0 + 3 + int(fy * 14), INK)
        shown = st.read_zones(bytes(rgb), 1280, 800, 7, weights, FONT)[0][-3:]
        self.assertEqual([(row['label'], row['you']) for row in shown],
                         [('GET /?you=k3x9', True), ('GET / thank you', False),
                          (labels[2], False)])
        self.assertEqual(st.zones_text([shown[:2]], ['Web']),
                         'Web\n  v HTTP   GET /?you=k3x9 [you]\n  v HTTP   GET / thank you')

    def test_expect_compares_the_whole_reading(self):
        d = tempfile.mkdtemp()
        p, want = Path(d) / 's.ppm', Path(d) / 'want.txt'
        p.write_bytes(ppm(64, 48, bytes(canvas(64, 48))))
        want.write_text('status: \ncounts: \nzone 0\n', encoding='utf-8')
        self.assertEqual(st.main(['--ppm', str(p), '--zones', '1:1', '--expect', str(want)]),
                         0)
        want.write_text('status: \ncounts: \nzone 0\n  v x\n', encoding='utf-8')
        self.assertEqual(st.main(['--ppm', str(p), '--zones', '1:1', '--expect', str(want)]),
                         1)


if __name__ == '__main__':
    unittest.main()
