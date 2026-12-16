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
"""
import argparse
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


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--serial', required=True, help='the serial log (UTF-8)')
    ap.add_argument('--ppm', required=True, help="QEMU's screendump (P6)")
    ap.add_argument('--png', help='also write the screendump as this PNG')
    ap.add_argument('--zoom', type=int, default=1, help='pixels per screen pixel in --png')
    ap.add_argument('--console', action='store_true',
                    help="the serial log's log lines drew the screen (a host's event log)")
    ap.add_argument('--status', metavar='REGEX',
                    help='the status line, read from the screendump, must match REGEX')
    args = ap.parse_args(argv)
    ok = check(Path(args.serial).read_text(encoding='utf-8', errors='replace'), args.ppm,
               console=args.console, status=re.compile(args.status) if args.status else None)
    if args.png:
        w, h, rgb = read_ppm(args.ppm)
        write_png(args.png, w, h, rgb, args.zoom)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
