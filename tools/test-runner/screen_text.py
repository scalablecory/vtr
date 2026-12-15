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

exits 0 when they match; prints the size, the grid, and the first cells that differ.
`--png` writes the screendump as a PNG (zoomed N times), for a README or a reviewer.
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
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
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


def check(serial, ppm, font=None, out=print):
    """Whether the screendump at PPM is the grid SERIAL's `screen:` lines draw; prints why
    not (at most five differing cells)."""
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
    ops = replay(serial, grid)
    if ops == 0:
        out('screen_text: no `screen:` lines in the serial log')
        return False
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
                    out('screen_text: cell row %d column %d differs (expected U+%04X, colours %d on %d)'
                        % (r, c, cp, fg, bg))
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
    args = ap.parse_args(argv)
    ok = check(Path(args.serial).read_text(encoding='utf-8', errors='replace'), args.ppm)
    if args.png:
        w, h, rgb = read_ppm(args.ppm)
        write_png(args.png, w, h, rgb, args.zoom)
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
