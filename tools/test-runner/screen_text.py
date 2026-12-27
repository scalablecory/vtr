#!/usr/bin/env python3
"""What a text_grid screen must look like, from the serial log that drove it, against a
QEMU screendump (decision 0108, item 28).

An image that draws with libraries/media/text-grid prints each grid operation on its
serial console (platforms/uefi-common/demo/display_demo.cpp):

    display: WxH, ...                  the framebuffer's size
    screen: status FG BG TEXT          grid.status(TEXT, {FG, BG})
    screen: write FG BG TEXT           grid.write(TEXT, {FG, BG})
    screen: end                        grid.end_line()

This module replays them on a model of the grid of its own (layout, U+FFFD, wrapping
with an indent, scrolling) and renders the cells with the font read from its source
(libraries/media/text-grid/font/vtr-8x16.txt, through tools/font/gen_font.py's parser)
and the palette below: an oracle apart from the C++ code, which shares only the font's
drawing. The rendering must equal the screendump pixel for pixel.

    screen_text.py --serial LOG --ppm SCREEN.ppm [--png OUT.png] [--zoom N]
                   [--console [--status REGEX]]

exits 0 when they match; prints the size, the grid, and the first cells that differ.
`--png` writes the screendump as a PNG (zoomed N times), for a README or a reviewer.

`--console` is for a host's event log (text_grid::log_sink, decision 0108 item 26), which
echoes nothing: each log line of the serial console (log's console sink, coloured with
SGR) is the display's line, the SGR colours its cells' palette colours, so the serial log
itself is the replay. `--status REGEX` reads the status line back from the screendump
(it shows a clock and counters the serial log has not) and requires it to match.

`--zones LANES:W1:W2...` is for canvas::zoned_sink's screen (decision 0244), which draws
shapes no replay predicts pixel for pixel: it reads the screendump back instead. The
layout is computed as zoned_sink's (`zoned_places` and `zoned_layout`, mirrored from
libraries/media/canvas/src/zoned_draw.cpp: change both); each row's text is matched cell
by cell against the font's glyphs (`read_text`), each mark (ring, check, cross, dash,
"?", dot) by its pixels (`read_mark`), a live row by its tinted background, and each
lane of the waterfall by its sub-rows' bars and its "+N" badge (`read_waterfall`). It
prints the status text, the lanes and each zone's rows; `--expect FILE` compares that
whole with a file.
An image prints `display: WxH, zoned, scale S, N lanes, zones W1:W2...` on its serial
console (`zoned_shape` reads it), so the QEMU tests need no layout of their own; with a
scan code (zoned_config::scan_code), `, code W` ends it (`zoned_code`), and `--code W`
reads the QR code in that corner at the bottom right of the last row of zones (`read_code`,
decoding it as ISO/IEC 18004 places it) and its caption, the last row's text read short
of it.
"""
import argparse
import collections
import importlib.util
from pathlib import Path
import re
import struct
import sys
import zlib

ROOT = Path(__file__).resolve().parents[2]
REPLACEMENT = 0xFFFD
GLYPH_W, GLYPH_H = 8, 16
SCALE_W, SCALE_H = 1280, 720  # text_grid::scale_width, scale_height
MIN_COLUMNS, MIN_ROWS = 8, 2  # text_grid::min_columns, min_rows
WRAP_INDENT = 2  # text_grid::grid::wrap_indent
DEFAULT = (7, 0)  # text_grid::attribute{}: white on black
# text_grid::palette (libraries/media/text-grid/include/vtr/text_grid/pixel.hpp): change both.
PALETTE = [
    (0x12, 0x12, 0x12), (0xcc, 0x33, 0x33), (0x33, 0xaa, 0x44), (0xcc, 0xaa, 0x22),
    (0x33, 0x66, 0xcc), (0xaa, 0x44, 0xaa), (0x22, 0xaa, 0xaa), (0xcc, 0xcc, 0xcc),
    (0x66, 0x66, 0x66), (0xff, 0x55, 0x55), (0x55, 0xee, 0x66), (0xff, 0xee, 0x55),
    (0x66, 0x99, 0xff), (0xee, 0x77, 0xee), (0x55, 0xee, 0xee), (0xff, 0xff, 0xff),
]


def load_font():
    """{code point: [16 row strings of '#'/'.']} from the font's source."""
    spec = importlib.util.spec_from_file_location('gen_font', ROOT / 'tools/font/gen_font.py')
    gen_font = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(gen_font)
    return gen_font.parse(gen_font.SOURCE.read_text(encoding='utf-8'), str(gen_font.SOURCE))


def layout(width, height):
    """(scale, columns, rows) of a grid over WIDTH x HEIGHT, or None if it is too small."""
    s = max(1, min(width // SCALE_W, height // SCALE_H))
    cols, rows = width // (GLYPH_W * s), height // (GLYPH_H * s)
    if cols < MIN_COLUMNS or rows < MIN_ROWS:
        return None
    return s, cols, rows


def drawn(ch, font):
    """The code point a character is drawn as: a tab as a space, anything the font lacks
    (controls included) as U+FFFD."""
    cp = 0x20 if ch == '\t' else ord(ch)
    return cp if cp in font and cp >= 0x20 else REPLACEMENT


class Grid:
    """The grid's cells, each (code point, fg, bg): row 0 the status line, then the log."""

    def __init__(self, columns, rows, font):
        self.columns, self.rows, self.font = columns, rows, font
        self.status_row = self.blank()
        self.log = []
        self.open = False
        self.column = 0

    def blank(self, attr=DEFAULT):
        return [(0x20,) + attr] * self.columns

    def status(self, text, attr):
        row = [(drawn(ch, self.font),) + attr for ch in text[:self.columns]]
        self.status_row = row + self.blank(attr)[len(row):]

    def begin_row(self, indent):
        self.log.append(self.blank())
        if len(self.log) > self.rows - 1:
            self.log.pop(0)
        self.column = indent

    def write(self, text, attr):
        for ch in text:
            if ch == '\n':
                self.end()
                continue
            if not self.open:
                self.begin_row(0)
                self.open = True
            elif self.column >= self.columns:
                self.begin_row(WRAP_INDENT)
            self.log[-1][self.column] = (drawn(ch, self.font),) + attr
            self.column += 1

    def end(self):
        if not self.open:
            self.begin_row(0)
        self.open = False

    def cells(self):
        rows = [self.status_row] + self.log
        return rows + [self.blank()] * (self.rows - len(rows))


SCREEN = re.compile(r'screen: (?:(status|write) (\d+) (\d+) (.*)|end)$')
# The status line's colours: text_grid::status_attribute
# (libraries/media/text-grid/include/vtr/text_grid/log_sink.hpp): change both.
STATUS = (15, 4)
# A line of log's console sink (libraries/core/log/include/vtr/log/console.hpp): its time,
# uptime, UTC or an approximate UTC (`~HH:MM:SS.cc`, write_approximate_timestamp), then the
# level's letter, coloured or not.
CONSOLE_LINE = re.compile(
    r'(?:\+\d+\.\d{3}|\d\d:\d\d:\d\d\.\d{3}|~\d\d:\d\d:\d\d\.\d\d) '
    r'(?:\x1b\[\d+m)?[DINWE](?:\x1b\[0m)? ')
SGR = re.compile(r'\x1b\[(\d+)m')


def sgr_attribute(code):
    """The (fg, bg) a console SGR code selects: 0 the default, 30-37 and 90-97 a palette
    colour on black (log::sgr_foreground)."""
    if 30 <= code <= 37:
        return (code - 30, 0)
    if 90 <= code <= 97:
        return (code - 90 + 8, 0)
    return DEFAULT


def replay_console(serial, grid):
    """Draws each log line of the serial log on GRID as text_grid::log_sink does: the
    line's text, each part in the colour its SGR codes give, then the end of the line.
    Returns how many lines."""
    count = 0
    for line in serial.splitlines():
        if not CONSOLE_LINE.match(line):
            continue
        count += 1
        attr, at = DEFAULT, 0
        for m in SGR.finditer(line):
            grid.write(line[at:m.start()], attr)
            attr, at = sgr_attribute(int(m.group(1))), m.end()
        grid.write(line[at:], attr)
        grid.end()
    return count


def read_row(rgb, width, scale, row, columns, font, attr):
    """The text of cell row ROW of the screendump, drawn in ATTR (fg, bg), each cell matched
    against the font's glyphs; None when a cell has another colour or no glyph's shape."""
    ink, paper = bytes(PALETTE[attr[0]]), bytes(PALETTE[attr[1]])
    shapes = {tuple(rows): cp for cp, rows in font.items()}
    text = []
    for c in range(columns):
        rows = []
        for gy in range(GLYPH_H):
            y = (row * GLYPH_H + gy) * scale
            bits = ''
            for gx in range(GLYPH_W):
                at = (y * width + (c * GLYPH_W + gx) * scale) * 3
                pixel = rgb[at:at + 3]
                if pixel == ink:
                    bits += '#'
                elif pixel == paper:
                    bits += '.'
                else:
                    return None
            rows.append(bits)
        cp = shapes.get(tuple(rows))
        if cp is None:
            return None
        text.append(chr(cp))
    return ''.join(text)


def replay(serial, grid):
    """Applies the log's `screen:` lines to GRID; returns how many."""
    count = 0
    for line in serial.splitlines():  # a "\r\n" is one break: no "\r" stays
        m = SCREEN.match(line)  # match: the line starts with "screen:"
        if not m:
            continue
        count += 1
        if m.group(1) is None:
            grid.end()
        elif m.group(1) == 'status':
            grid.status(m.group(4), (int(m.group(2)), int(m.group(3))))
        else:
            grid.write(m.group(4), (int(m.group(2)), int(m.group(3))))
    return count


def render(cells, width, height, scale, font):
    """The RGB bytes (WIDTH x HEIGHT) of CELLS at SCALE: the background, then each cell."""
    out = bytearray(bytes(PALETTE[0]) * (width * height))
    for r, row in enumerate(cells):
        for c, (cp, fg, bg) in enumerate(row):
            glyph = font[cp]
            ink, paper = bytes(PALETTE[fg]), bytes(PALETTE[bg])
            for gy in range(GLYPH_H * scale):
                bits = glyph[gy // scale]
                line = b''.join((ink if bits[gx // scale] == '#' else paper)
                                for gx in range(GLYPH_W * scale))
                y = r * GLYPH_H * scale + gy
                at = (y * width + c * GLYPH_W * scale) * 3
                out[at:at + len(line)] = line
    return bytes(out)


def read_ppm(path):
    """(width, height, rgb bytes) of a binary PPM (P6, maxval 255), as QEMU's screendump."""
    data = Path(path).read_bytes()
    fields, pos = [], 0
    while len(fields) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b'#':
            pos = data.index(b'\n', pos)
            continue
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[pos:end])
        pos = end
    if fields[0] != b'P6' or fields[3] != b'255':
        raise ValueError('not a P6 PPM with maxval 255')
    w, h = int(fields[1]), int(fields[2])
    return w, h, data[pos + 1:pos + 1 + w * h * 3]


def write_png(path, width, height, rgb, zoom=1):
    """An RGB PNG of the picture, each pixel ZOOM x ZOOM."""
    def chunk(kind, body):
        crc = struct.pack('>I', zlib.crc32(kind + body))
        return struct.pack('>I', len(body)) + kind + body + crc
    rows = []
    for y in range(height):
        line = rgb[y * width * 3:(y + 1) * width * 3]
        if zoom > 1:
            line = b''.join(line[x:x + 3] * zoom for x in range(0, len(line), 3))
        rows += [b'\x00' + line] * zoom
    Path(path).write_bytes(
        b'\x89PNG\r\n\x1a\n'
        + chunk(b'IHDR', struct.pack('>IIBBBBB', width * zoom, height * zoom, 8, 2, 0, 0, 0))
        + chunk(b'IDAT', zlib.compress(b''.join(rows), 6)) + chunk(b'IEND', b''))


def check(serial, ppm, font=None, out=print, console=False, status=None):
    """Whether the screendump at PPM is the grid SERIAL's `screen:` lines draw, or with
    CONSOLE its log lines (replay_console); prints why not (at most five differing cells).
    STATUS, a compiled pattern, reads the status line from the screendump instead
    (read_row, in the STATUS colours) and requires it to match: a host's status shows a
    clock the serial log does not."""
    font = font or load_font()
    width, height, rgb = read_ppm(ppm)
    m = re.search(r'^display: (\d+)x(\d+),', serial, re.MULTILINE)
    if m and (int(m.group(1)), int(m.group(2))) != (width, height):
        out('screen_text: the display is %sx%s, the screendump %dx%d'
            % (m.group(1), m.group(2), width, height))
        return False
    shape = layout(width, height)
    if shape is None:
        out('screen_text: a %dx%d screen holds no grid' % (width, height))
        return False
    scale, columns, rows = shape
    grid = Grid(columns, rows, font)
    ops = replay_console(serial, grid) if console else replay(serial, grid)
    if ops == 0:
        out('screen_text: no %s lines in the serial log' % ('log' if console else '`screen:`'))
        return False
    if status is not None:
        shown = read_row(rgb, width, scale, 0, columns, font, STATUS)
        if shown is None or not status.match(shown.rstrip(' ')):
            out('screen_text: the status line %r does not match %r' % (shown, status.pattern))
            return False
        out('screen_text: the status line is %r' % shown.rstrip(' '))
        grid.status(shown.rstrip(' '), STATUS)
    cells = grid.cells()
    want = render(cells, width, height, scale, font)
    out('screen_text: %dx%d, %d columns, %d rows, scale %d, %d operations'
        % (width, height, columns, rows, scale, ops))
    if want == rgb:
        out('screen_text: the screendump matches, pixel for pixel')
        return True
    bad = 0
    cell_w, cell_h = GLYPH_W * scale, GLYPH_H * scale
    for r in range(rows):
        for c in range(columns):
            differs = any(
                want[((r * cell_h + y) * width + c * cell_w) * 3:
                     ((r * cell_h + y) * width + (c + 1) * cell_w) * 3]
                != rgb[((r * cell_h + y) * width + c * cell_w) * 3:
                       ((r * cell_h + y) * width + (c + 1) * cell_w) * 3]
                for y in range(cell_h))
            if differs:
                if bad < 5:
                    cp, fg, bg = cells[r][c]
                    out('screen_text: cell row %d column %d differs '
                        '(expected U+%04X, colours %d on %d)' % (r, c, cp, fg, bg))
                bad += 1
    if bad == 0:
        out('screen_text: the margins differ (expected the background colour)')
    else:
        out('screen_text: %d cells differ' % bad)
    return False


# The zoned display (libraries/media/canvas, zoned_draw.cpp's lay_out and draw_row): its
# geometry at scale 1, multiplied by the scale. The distances are read from canvas's
# zoned_layout.hpp, which zoned_draw.cpp draws by, so the two cannot drift; what is left here
# (draw_row's columns' gaps) is mirrored there: change both.
ZONED_LAYOUT_HEADER = ROOT / 'libraries/media/canvas/include/vtr/canvas/zoned_layout.hpp'
LAYOUT_CONSTANT = re.compile(r'^inline constexpr std::int32_t (\w+) = (\d+);$', re.MULTILINE)


def load_layout(path=ZONED_LAYOUT_HEADER):
    """zoned_layout.hpp's constants as a {name: value} dict."""
    return {name: int(value) for name, value in LAYOUT_CONSTANT.findall(path.read_text())}


L = load_layout()
ZONED_SCALE_W, ZONED_SCALE_H = L['scale_width'], L['scale_height']
ZONE_LINES = 32  # canvas::zone_lines
ZONED_LINE = re.compile(
    r'^display: (\d+)x(\d+), zoned, scale (\d+), (\d+) lanes, zones ([\d:|]+)'
    r'(?:, code (\d+))?', re.MULTILINE)
# A zone's row narrower than this (scale 1) has no start time and the narrow state column;
# one narrower than SHORT_START_WIDTH its start to the second (in SHORT_START cells) and the
# narrow state column; a wider row, the start in START cells.
NARROW_ROW_WIDTH = L['narrow_row_width']
SHORT_START_WIDTH = L['short_start_width']
START, SHORT_START = L['start_glyphs'], L['short_start_glyphs']
WIDE_STATE, NARROW_STATE = L['wide_state_glyphs'], L['narrow_state_glyphs']
# A screen narrower than this (scale 1) stacks the zones beside one another, each at the full
# width.
BESIDE_MIN_WIDTH = L['beside_min_width']
# From the screen's top to the first lane's top, and the tracks' left end, at scale 1.
LANE_TOP = L['status_height'] + L['caption_top'] + L['caption_height'] + L['caption_gap']
TRACK_LEFT = L['margin'] + L['lane_names']


def parse_weights(text):
    """The zones' weights from `W1:W2|W3`: a zone after "|" sits beside the one before it
    (zone_spec::beside), its weight given as 0 (a real weight is never 0)."""
    return [0 if i and sep == '|' else int(w)
            for i, (sep, w) in enumerate(re.findall(r'(^|[:|])(\d+)', text))]


def zoned_shape(serial):
    """(width, height, scale, lanes, [weights]) from the host's `display:` line of a zoned
    display (parse_weights' list), or None."""
    m = ZONED_LINE.search(serial)
    if not m:
        return None
    return (int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)),
            parse_weights(m.group(5)))


def zoned_code(serial):
    """The width at scale 1 of the scan code's corner the host's `display:` line names
    (zoned_config::scan_code: `, code W` at its end), or 0 without one."""
    m = ZONED_LINE.search(serial)
    return int(m.group(6)) if m and m.group(6) else 0


def zoned_places(width, height, lanes, weights, code=0, size=None):
    """The zones' bodies and the scan code's corner as canvas's detail/zoned_places.hpp
    places them: ([(left, top, width, height)] of each zone's body, the scale, and the
    corner as (left, top, width, height, whole, on_panel), or None without CODE (its width
    at scale 1: zoned_code), as tall as a code SIZE modules on a side needs (SCAN_SIZE, or
    a larger one shown). The corner is at the bottom right of the last row of zones: in
    the last zone's body when that zone spans its row's height (on_panel; the rows beside
    it stop short of it, row_width), else a column at the row's right that its stacked
    zones stop short of; `whole` when it holds the code and its caption, not the caption
    alone."""
    s = max(1, min(width // ZONED_SCALE_W, height // ZONED_SCALE_H))
    lane_top, margin, inset = LANE_TOP * s, L['margin'] * s, L['zone_inset'] * s
    waterfall_end = lane_top + lanes * L['lane_pitch'] * s + L['waterfall_foot'] * s
    top, bottom = waterfall_end + L['zones_top'] * s, height - L['zones_bottom'] * s
    gap = L['zone_gap'] * s
    square = ((size or SCAN_SIZE) + 2 * L['code_quiet']) * L['code_module'] * s
    code_h = square + (L['code_caption_gap'] + L['caption_height']) * s
    code_w = code * s

    def corner_in(left, top, w, h, on_panel):
        whole = h >= code_h
        high = code_h if whole else L['caption_height'] * s
        return (left + w - code_w, top + h - high, code_w, high, whole, on_panel)

    def body_of(left, zone_top, w, h):
        header_bottom = zone_top + (L['zone_header_top'] + L['zone_header_height']) * s
        return [left + inset, header_bottom, w - 2 * inset,
                max(0, zone_top + h - inset - header_bottom)]

    starts = [i for i, weight in enumerate(weights) if weight]
    space = max(0, bottom - top - (len(starts) - 1) * gap)
    total = sum(weights)
    stacked = width < BESIDE_MIN_WIDTH * s
    y, bodies, corner = top, [], None
    for n, first in enumerate(starts):
        last = starts[n + 1] if n + 1 < len(starts) else len(weights)
        last_row = n + 1 == len(starts)
        h = bottom - y if last_row else space * weights[first] // total
        across, row_width = last - first, width - 2 * margin
        column = code and last_row and stacked and across > 1
        if column:
            corner = corner_in(margin, y, row_width, h, False)
            row_width -= code_w
        for i in range(first, last):
            if stacked:  # the row's height split, each zone its whole width
                each = (h - (across - 1) * gap) // across
                left, zone_w = margin, row_width
                zone_top = y + (i - first) * (each + gap)
                zone_h = y + h - zone_top if i + 1 == last else each
            else:
                each = (row_width - (across - 1) * gap) // across
                left = margin + (i - first) * (each + gap)
                zone_w = margin + row_width - left if i + 1 == last else each
                zone_top, zone_h = y, h
            bodies.append(body_of(left, zone_top, zone_w, zone_h))
        if code and last_row and not column:  # in the last zone's body, at its corner
            corner = corner_in(*bodies[-1], True)
        y += h + gap
    return [tuple(body) for body in bodies], s, corner


def row_width(corner, left, top, w, h):
    """The width of a row at (LEFT, TOP), W by H, as draw_row cuts it: up to the corner's
    left edge when the row overlaps the corner (zoned_places), else W."""
    if corner and left < corner[0] + corner[2] and corner[0] < left + w and \
            top < corner[1] + corner[3] and corner[1] < top + h:
        return max(0, corner[0] - left)
    return w


def zoned_layout(width, height, lanes, weights, code=0):
    """[(left, top, width, rows)] of each zone's body (its rows' column: row r's top is
    top + r * row height), the scale and the row height, as lay_out computes them. A weight
    of 0 is a zone beside the one before it (parse_weights), stacked under it on a screen
    narrower than BESIDE_MIN_WIDTH; CODE, the scan code's corner's width (zoned_places)."""
    bodies, s, _ = zoned_places(width, height, lanes, weights, code)
    row_h, zones = L['row_height'] * s, []
    for left, top, w, h in bodies:
        rows = min(ZONE_LINES, h // row_h)
        zones.append((left, top + h - rows * row_h, w, rows))
    return zones, s, row_h


def _pixel(rgb, width, x, y):
    at = (y * width + x) * 3
    return rgb[at:at + 3]


def _differs(a, b, by=96):
    return sum(abs(p - q) for p, q in zip(a, b)) > by


def read_text(rgb, width, x, y, cells, scale, shapes, paper):
    """CELLS glyphs from (X, Y): a pixel is the glyph's when it differs from PAPER; a cell no
    glyph has the shape of reads as U+FFFD. Trailing spaces are dropped."""
    out = []
    for c in range(cells):
        rows = []
        for gy in range(GLYPH_H):
            py = y + gy * scale + scale // 2
            rows.append(''.join(
                '#' if _differs(_pixel(rgb, width, x + (c * GLYPH_W + gx) * scale + scale // 2,
                                       py), paper) else '.'
                for gx in range(GLYPH_W)))
        out.append(chr(shapes.get(tuple(rows), REPLACEMENT)))
    return ''.join(out).rstrip(' ')


# Where each mark has ink, in its box's fractions (shapes.hpp's check and cross, the ring of
# radius 5.2 in 14, the event's dot, the dash): the first that fits names the state.
MARKS = [
    ('failed', [(0.25, 0.25), (0.75, 0.75), (0.75, 0.25), (0.25, 0.75), (0.5, 0.5)], []),
    ('done', [(0.21, 0.53), (0.41, 0.71), (0.79, 0.30)], [(0.25, 0.25), (0.75, 0.75)]),
    ('live', [(0.5, 0.13), (0.87, 0.5), (0.5, 0.87), (0.13, 0.5)], [(0.5, 0.5)]),
    ('cancelled', [(0.3, 0.5), (0.7, 0.5)], [(0.5, 0.3), (0.5, 0.7)]),
    ('event', [(0.5, 0.5)], [(0.5, 0.13), (0.13, 0.5), (0.25, 0.25)]),
]


def read_mark(rgb, width, left, top, box, paper):
    """The state the mark in the box at (LEFT, TOP) shows, or 'unknown' for none of them."""
    def inked(fx, fy):
        return _differs(_pixel(rgb, width, left + int(fx * box), top + int(fy * box)), paper,
                        48)
    for state, ink, clear in MARKS:
        if all(inked(*p) for p in ink) and not any(inked(*p) for p in clear):
            return state
    return 'unknown'


def read_zones(rgb, width, height, lanes, weights, font=None, code=0):
    """What each zone of a zoned display shows: per zone, its shown rows top to bottom as
    dicts (state, start, category, label, words: the state's text, took: the duration,
    chain: in the newest request's chain, you: the visitor's own), an empty row as None.
    CODE is the scan code's corner's width (zoned_code), which the rows beside it stop
    short of (row_width)."""
    font = font or load_font()
    shapes = {tuple(rows): cp for cp, rows in font.items()}
    zones, s, row_h = zoned_layout(width, height, lanes, weights, code)
    corner = zoned_places(width, height, lanes, weights, code)[2]
    box, out = L['mark_box'] * s, []
    for left, top, zone_w, rows in zones:
        shown = []
        for r in range(rows):
            y0 = top + r * row_h
            w = row_width(corner, left, y0, zone_w, row_h)
            mark_left, mark_top = left + 4 * s, y0 + (row_h - box) // 2
            paper = _pixel(rgb, width, mark_left + box + 3 * s, y0 + 1)
            ty = y0 + (row_h - GLYPH_H * s) // 2
            # A narrow row (zones side by side) has no start time and a narrower state; a
            # short-start one its start to the second and the narrower state.
            narrow = w < NARROW_ROW_WIDTH * s
            short_start = w < SHORT_START_WIDTH * s
            x, start = mark_left + box + 10 * s, ''
            if not narrow:
                start_cells = SHORT_START if short_start else START
                start = read_text(rgb, width, x, ty, start_cells, s, shapes, paper)
                x += start_cells * GLYPH_W * s + 10 * s
            category = read_text(rgb, width, x, ty, 5, s, shapes, paper)
            x += 5 * GLYPH_W * s + 10 * s
            state_cells = NARROW_STATE if short_start else WIDE_STATE
            state_left = left + w - 4 * s - 8 * GLYPH_W * s - 10 * s - state_cells * GLYPH_W * s
            cells = (state_left - 10 * s - x) // (GLYPH_W * s)
            label = read_text(rgb, width, x, ty, cells, s, shapes, paper)
            # The visitor's own: "you" after a space in the label column's last cells
            # (layout's you_glyphs), the label cut short of them.
            you = cells > L['you_glyphs'] and label.endswith(' you') and \
                len(label) == cells
            if you:
                label = label[:-L['you_glyphs']].rstrip(' ')
            words = read_text(rgb, width, state_left, ty, state_cells, s, shapes, paper)
            if not (start or category or label or words):
                shown.append(None)
                continue
            took_left = left + w - 4 * s - 8 * GLYPH_W * s
            took = read_text(rgb, width, took_left, ty, 8, s, shapes, paper).strip(' ')
            mark = read_text(rgb, width, mark_left + (box - GLYPH_W * s) // 2, ty, 1, s, shapes,
                             paper)
            # A live line lies on a band of its own (the palette's live_row), unlike the
            # zone's panel just left of the rows.
            panel = _pixel(rgb, width, left - 4 * s, y0 + row_h // 2)
            if mark == '?':
                state = 'unknown'
            elif paper != panel:
                state = 'live'
            else:
                state = read_mark(rgb, width, mark_left, mark_top, box, paper)
            if state == 'event':  # no state: the label runs on to the duration's column
                label = read_text(rgb, width, x, ty, (took_left - 10 * s - x) // (GLYPH_W * s),
                                  s, shapes, paper)
                words = ''
            # In the newest request's chain: a strip of its lane's colour at the row's left
            # edge (layout's chain_strip), where a row has its background.
            chain = _differs(_pixel(rgb, width, left + s, y0 + row_h // 2), paper, 48)
            shown.append({'state': state, 'start': start, 'category': category,
                          'label': label, 'words': words, 'took': took, 'chain': chain,
                          'you': you})
        out.append(shown)
    return out


def read_waterfall(rgb, width, height, lanes, font=None):
    """What each lane of a zoned display's waterfall shows, as zoned_draw.cpp's
    draw_lane draws it: per lane a dict, `bars` the bars of each sub-row in use top to
    bottom (a sub-row is a band of the track's rows with ink, a bar a run of ink across it),
    `more` the "+N" badge's count (0 without one) and `height` its track's height in pixels
    (a lane's height follows its sub-rows, so the tracks are found from the pixels: each is
    a run of rows at the tracks' left end that are not the ground)."""
    font = font or load_font()
    shapes = {tuple(rows): cp for cp, rows in font.items()}
    s = max(1, min(width // ZONED_SCALE_W, height // ZONED_SCALE_H))
    lane_top, track_left = LANE_TOP * s, TRACK_LEFT * s
    right = width - (L['margin'] + L['lane_counts']) * s  # the tracks' right end
    out = []
    if right <= track_left:
        return out
    # The tracks: past their rounded corners, the now mark at their right end is always
    # drawn, so a run of rows where it differs from the ground is a track.
    ground = _pixel(rgb, width, track_left - 4 * s, lane_top - 2 * s)
    mark_x, area_end = right - s, lane_top + lanes * L['lane_pitch'] * s
    tracks, start = [], None
    for y in range(lane_top, area_end + 1):
        inside = y < area_end and _differs(_pixel(rgb, width, mark_x, y), ground, 48)
        if inside and start is None:
            start = y
        elif not inside and start is not None:
            tracks.append((start, y - start))
            start = None
    if not tracks:  # no now mark where it should be: none drawn
        return out
    # The tracks' colour, one for every lane: the commonest along all their middle rows (a
    # lane a long bar fills is outvoted by the others).
    track = collections.Counter(
        bytes(_pixel(rgb, width, x, top + h // 2))
        for top, h in tracks for x in range(track_left, right)).most_common(1)[0][0]
    for track_top, track_h in tracks[:lanes]:
        top, row_h = track_top - 3 * s, track_h + 6 * s
        # The badge: its text ends a glyph before the track's end; one to three digits.
        more, scan_end = 0, right - 2 * s  # the now mark's 2 pixels are not a bar's
        for cells in range(2, 5):
            x0 = right - GLYPH_W * s - cells * GLYPH_W * s
            text = read_text(rgb, width, x0, top + (row_h - GLYPH_H * s) // 2, cells, s,
                             shapes, _pixel(rgb, width, x0 - s, top + s))
            if re.fullmatch(r'\+\d+', text):
                more, scan_end = int(text[1:]), x0 - 2 * s
                break
        bands, runs_in_band = [], 0
        for y in range(track_top + s, track_top + track_h - s):
            runs, inked = 0, False
            for x in range(track_left + 4 * s, scan_end):
                ink = _differs(_pixel(rgb, width, x, y), track, 48)
                runs += 1 if ink and not inked else 0
                inked = ink
            if runs:
                runs_in_band = max(runs_in_band, runs)
            elif runs_in_band:
                bands.append(runs_in_band)
                runs_in_band = 0
        if runs_in_band:
            bands.append(runs_in_band)
        out.append({'bars': bands, 'more': more, 'height': track_h})
    return out


def waterfall_text(lanes):
    """read_waterfall's lanes, one line each: the bars per sub-row, then "+N"."""
    return '\n'.join('lane %d: %s%s' % (i, ' '.join(str(b) for b in lane['bars']) or '-',
                                        ' +%d' % lane['more'] if lane['more'] else '')
                     for i, lane in enumerate(lanes))


def _status_text(rgb, width, height, font, x, cells):
    """CELLS glyphs of a zoned display's status bar from layout pixel X (its scale applied),
    and the scale."""
    font = font or load_font()
    s = max(1, min(width // ZONED_SCALE_W, height // ZONED_SCALE_H))
    shapes = {tuple(rows): cp for cp, rows in font.items()}
    paper = _pixel(rgb, width, 4 * s, 2 * s)
    top = (L['status_height'] * s - s - GLYPH_H * s) // 2
    return read_text(rgb, width, x(s), top, cells(s), s, shapes, paper)


def read_status(rgb, width, height, font=None):
    """The status bar's left text of a zoned display (the host's)."""
    return _status_text(rgb, width, height, font, lambda s: L['margin'] * s,
                        lambda s: (width - 2 * L['margin'] * s - L['status_counts'] * s) //
                        (GLYPH_W * s))


def read_counts(rgb, width, height, font=None):
    """The status bar's right part of a zoned display: "N in flight   M served", with
    "X% busy" between them where the host gives its busy share. Right-aligned in a part
    status_counts wide, a whole number of glyphs, so its glyphs fall on that part's cells."""
    return _status_text(rgb, width, height, font,
                        lambda s: width - (L['margin'] + L['status_counts']) * s,
                        lambda s: L['status_counts'] // GLYPH_W).lstrip(' ')


# The scan code's corner, as zoned_draw.cpp's draw_code draws it (mirrored there: change
# both): a version 2 symbol (canvas::scan_base_version) with code_quiet light modules around
# it, or a version 3 one (scan_max_version, an IPv6 address's), for which the corner grows,
# a module code_module pixels at scale 1, its square at the corner's top right (the corner
# where zoned_places puts it); the caption code_caption_gap under the square, centred on it
# within the corner, or at the corner's top when the corner holds the caption alone.
SCAN_SIZE = 25
SCAN_SIZES = (25, 29)
# ISO/IEC 18004:2015's format information (7.9): its XOR mask, the BCH (15, 5) generator,
# the error correction level of its two top bits (Table 12), and where each copy's bit k
# lies, as (column, row) of a symbol `size` modules wide (Figure 25).
FORMAT_XOR, FORMAT_GENERATOR = 0x5412, 0x537
FORMAT_LEVELS = {1: 'L', 0: 'M', 3: 'Q', 2: 'H'}
# Table 10's masks, with i the row and j the column.
QR_MASKS = [
    lambda i, j: (i + j) % 2 == 0,
    lambda i, j: i % 2 == 0,
    lambda i, j: j % 3 == 0,
    lambda i, j: (i + j) % 3 == 0,
    lambda i, j: (i // 2 + j // 3) % 2 == 0,
    lambda i, j: (i * j) % 2 + (i * j) % 3 == 0,
    lambda i, j: ((i * j) % 2 + (i * j) % 3) % 2 == 0,
    lambda i, j: ((i + j) % 2 + (i * j) % 3) % 2 == 0,
]
# Versions 1 to 3 (Table 9): their codewords, and the data codewords among them by level,
# where they are one block (version 3's Q and H are two, which decode_qr does not read).
QR_CODEWORDS = {21: 26, 25: 44, 29: 70}
QR_DATA = {21: {'L': 19, 'M': 16, 'Q': 13, 'H': 9}, 25: {'L': 34, 'M': 28, 'Q': 22, 'H': 16},
           29: {'L': 55, 'M': 44}}


def _format_place(size):
    first = [(8, k) for k in range(6)] + [(8, 7), (8, 8), (7, 8)] + \
        [(14 - k, 8) for k in range(9, 15)]
    second = [(size - 1 - k, 8) for k in range(8)] + [(8, size - 15 + k) for k in range(8, 15)]
    return first, second


def _bch_format(data):
    rem = data << 10
    for bit in range(14, 9, -1):
        if rem >> bit & 1:
            rem ^= FORMAT_GENERATOR << (bit - 10)
    return (data << 10) | rem


def _qr_function(size, x, y):
    """Whether (x, y) of a version 1 to 3 symbol is a function module: a finder with its
    separator and format area, a timing pattern, the alignment pattern of version 2 (at 18)
    or 3 (at 22)."""
    near = size - 8
    if (x < 9 and y < 9) or (x >= near and y < 9) or (x < 9 and y >= near):
        return True
    if x == 6 or y == 6:
        return True
    return size > 21 and abs(x - (size - 7)) <= 2 and abs(y - (size - 7)) <= 2


def decode_qr(modules):
    """The bytes a version 1 to 3 symbol holds in byte mode, from MODULES[row][column] (True
    dark), with its level: (bytes, level), or (None, why). Its two format copies must agree
    and be a BCH code word, and the codewords past the data must be the pad 0xEC, 0x11;
    there is no error correction, as a screendump has no noise. Version 3 is read at L and M
    only (one block)."""
    size = len(modules)
    if size not in QR_CODEWORDS or any(len(row) != size for row in modules):
        return None, 'a symbol of %d rows is not version 1, 2 or 3' % size
    copies = []
    for place in _format_place(size):
        copies.append(sum(modules[y][x] << k for k, (x, y) in enumerate(place)))
    if copies[0] != copies[1]:
        return None, 'the format copies differ: %#06x, %#06x' % tuple(copies)
    bits = copies[0] ^ FORMAT_XOR
    if _bch_format(bits >> 10) != bits:
        return None, 'the format information %#06x is no code word' % copies[0]
    level, mask = FORMAT_LEVELS[bits >> 13], (bits >> 10) & 7
    if level not in QR_DATA[size]:
        return None, 'level %s of a %d-module symbol is in two blocks' % (level, size)
    stream = []
    for right in range(size - 1, 0, -2):
        if right <= 6:
            right -= 1
        upward = ((right + 1) & 2) == 0
        for step in range(size):
            y = size - 1 - step if upward else step
            for x in (right, right - 1):
                if not _qr_function(size, x, y):
                    stream.append(modules[y][x] != QR_MASKS[mask](y, x))
    codewords = [sum(b << (7 - k) for k, b in enumerate(stream[at:at + 8]))
                 for at in range(0, QR_CODEWORDS[size] * 8, 8)]
    data = codewords[:QR_DATA[size][level]]
    bit_text = ''.join('{:08b}'.format(c) for c in data)
    if bit_text[:4] != '0100':
        return None, 'mode %s is not byte mode' % bit_text[:4]
    count = int(bit_text[4:12], 2)
    end = 12 + 8 * count
    if end > len(bit_text):
        return None, 'a count of %d bytes past the data' % count
    body = bytes(int(bit_text[at:at + 8], 2) for at in range(12, end, 8))
    # The bytes end 4 bits past a codeword's boundary (the mode and count take 12): the
    # terminator's 4 zero bits fill it, then whole pad codewords.
    rest = bit_text[end:]
    if set(rest[:4]) - {'0'}:
        return None, 'no terminator after the bytes'
    pads = [int(rest[at:at + 8], 2) for at in range(4, len(rest), 8)]
    if pads != [(0xEC, 0x11)[k % 2] for k in range(len(pads))]:
        return None, 'the pad codewords are %s' % pads
    return body, level


def read_code(rgb, width, height, code, lanes, weights, font=None):
    """The scan code in the corner CODE wide (scale 1; zoned_code) of a zoned display of
    LANES lanes and the zones' WEIGHTS (parse_weights), where zoned_places puts it for a
    code of each of SCAN_SIZES (the first that holds a code, else the usual one's): (text,
    caption), the text None when the corner holds no code (or, too short for one, its
    caption alone), or a string saying why the symbol did not read when it holds one that
    does not."""
    # A larger code's square holds the usual one's top left module: a finder's, dark, so it
    # reads as no code at the usual size and is tried at its own.
    first = None
    for size in SCAN_SIZES:
        got = _read_code_of(rgb, width, height, code, lanes, weights, size, font)
        if got[0] is not None:
            return got
        first = first or got
    return first


def _read_code_of(rgb, width, height, code, lanes, weights, size, font):
    """read_code with the corner laid out for a code SIZE modules on a side."""
    font = font or load_font()
    shapes = {tuple(rows): cp for cp, rows in font.items()}
    _, s, corner = zoned_places(width, height, lanes, weights, code, size)
    if corner is None:
        return None, ''
    corner_left, top, corner_w, _, holds_code, _ = corner
    module, quiet = L['code_module'] * s, L['code_quiet']
    whole = (size + 2 * quiet) * module
    left = corner_left + corner_w - whole
    ground = _pixel(rgb, width, corner_left + s, top + s)
    light = _pixel(rgb, width, left + module // 2, top + module // 2)
    text = None
    if holds_code and _differs(light, ground):
        modules = [[_differs(_pixel(rgb, width, left + (quiet + x) * module + module // 2,
                                    top + (quiet + y) * module + module // 2), light)
                    for x in range(size)] for y in range(size)]
        body, why = decode_qr(modules)
        text = body.decode('utf-8', 'replace') if body is not None else 'unreadable: ' + why
    # The caption: centred under the square, so each length it may have is tried, longest
    # first; the one that reads whole, every cell a glyph, is it (a length a cell too long
    # reads a space at its end, which read_text drops).
    caption_top = top + whole + L['code_caption_gap'] * s if holds_code else top
    cells = corner_w // (GLYPH_W * s)
    caption = ''
    for n in range(cells, 0, -1):
        span = n * GLYPH_W * s
        x = min(corner_left + corner_w - span, left + (whole - span) // 2)
        shown = read_text(rgb, width, x, caption_top, n, s, shapes, ground)
        if len(shown) == n and chr(REPLACEMENT) not in shown:
            caption = shown
            break
    return text, caption


def zones_text(zones, names=None):
    """The rows read_zones found, one line each, as zoned_display's example prints them; a
    row in the newest request's chain starts with "|" in place of a space, and the
    visitor's own has " [you]" after its label."""
    marks = {'live': 'o', 'done': 'v', 'failed': 'x', 'cancelled': '-', 'unknown': '?',
             'event': '.'}
    lines = []
    for i, rows in enumerate(zones):
        lines.append(names[i] if names else 'zone %d' % i)
        for row in rows:
            if row is None:
                continue
            words = row['words']
            if row['state'] == 'live' and words.endswith('\u2026'):
                words = words[:-1]
            lines.append('%s %s %-6s %s%s%s' % ('|' if row.get('chain') else ' ',
                                                marks[row['state']], row['category'],
                                                row['label'], ' [you]' if row.get('you') else '',
                                                ': ' + words if words else ''))
    return '\n'.join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--serial', help='the serial log (UTF-8)')
    ap.add_argument('--zones', metavar='LANES:WEIGHT:...',
                    help="a zoned display's lanes and zone weights: print what it shows")
    ap.add_argument('--code', type=int, default=0, metavar='W',
                    help="with --zones: the scan code's corner, W wide at scale 1: read it")
    ap.add_argument('--expect', metavar='FILE',
                    help='with --zones: what it shows must equal FILE, line for line')
    ap.add_argument('--ppm', required=True, help="QEMU's screendump (P6)")
    ap.add_argument('--png', help='also write the screendump as this PNG')
    ap.add_argument('--zoom', type=int, default=1, help='pixels per screen pixel in --png')
    ap.add_argument('--console', action='store_true',
                    help="the serial log's log lines drew the screen (a host's event log)")
    ap.add_argument('--status', metavar='REGEX',
                    help='the status line, read from the screendump, must match REGEX')
    args = ap.parse_args(argv)
    if args.zones:
        lanes_text, _, weights_text = args.zones.partition(':')
        lanes, weights = int(lanes_text), parse_weights(weights_text)
        w, h, rgb = read_ppm(args.ppm)
        parts = ['status: %s' % read_status(rgb, w, h),
                 'counts: %s' % read_counts(rgb, w, h),
                 'code: %s, %s' % read_code(rgb, w, h, args.code, lanes, weights)
                 if args.code else '',
                 waterfall_text(read_waterfall(rgb, w, h, lanes)),
                 zones_text(read_zones(rgb, w, h, lanes, weights, code=args.code))]
        shown = '\n'.join(part for part in parts if part) + '\n'
        print(shown, end='')
        if args.expect and Path(args.expect).read_text(encoding='utf-8') != shown:
            print('screen_text: the zones differ from %s' % args.expect)
            return 1
        return 0
    if not args.serial:
        ap.error('--serial is required without --zones')
    ok = check(Path(args.serial).read_text(encoding='utf-8', errors='replace'), args.ppm,
               console=args.console, status=re.compile(args.status) if args.status else None)
    if args.png:
        w, h, rgb = read_ppm(args.ppm)
        write_png(args.png, w, h, rgb, args.zoom)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
