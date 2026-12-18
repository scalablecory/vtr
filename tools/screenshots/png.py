"""Lossless PNG work for hello-web's screenshots (tools/screenshots/screenshots.py): read a QEMU
screendump (PPM) or a browser's PNG, crop a page to its content, write the picture as an indexed PNG
when it has at most 256 colours (else RGB), and run the best PNG optimizer on this machine.

Pictures are (width, height, rgb): rgb holds width * height * 3 bytes, row after row.
Only what the screenshots need is read: 8-bit PNGs of colour type 0 (grey), 2 (RGB),
3 (palette) or 6 (RGBA, its alpha dropped: a browser's screenshot is opaque), not
interlaced; anything else is refused with a ValueError rather than misread.
"""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import zlib

SIGNATURE = b'\x89PNG\r\n\x1a\n'
# Channels per pixel of each colour type read.
CHANNELS = {0: 1, 2: 3, 3: 1, 6: 4}

# The optimizers in the order they are preferred, each with its command for one file in
# place: every one is lossless and strips metadata.
OPTIMIZERS = [
    ('oxipng', lambda exe, path: [exe, '-q', '-o', 'max', '--zopfli', '--strip', 'all', path]),
    ('zopflipng', lambda exe, path: [exe, '-y', '-m', path, path]),
    ('optipng', lambda exe, path: [exe, '-quiet', '-o7', '-strip', 'all', path]),
]
# Where `cargo install` and the user's own installs put a tool that is not on PATH.
USER_BIN_DIRS = ('~/.local/bin', '~/.cargo/bin')


def read_ppm(path):
    """The picture of a binary PPM (P6, maxval 255), as QEMU's screendump writes it."""
    data = Path(path).read_bytes()
    fields, pos = [], 0
    while len(fields) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b'#':
            pos = data.index(b'\n', pos)
            continue
        end = pos
        while end < len(data) and not data[end:end + 1].isspace():
            end += 1
        if end == pos:
            raise ValueError('%s: the PPM header is cut short' % path)
        fields.append(data[pos:end])
        pos = end
    if fields[0] != b'P6' or fields[3] != b'255':
        raise ValueError('%s: not a P6 PPM with maxval 255' % path)
    width, height = int(fields[1]), int(fields[2])
    rgb = data[pos + 1:pos + 1 + width * height * 3]
    if len(rgb) != width * height * 3:
        raise ValueError('%s: %d bytes of pixels, %dx%d needs %d' %
                         (path, len(rgb), width, height, width * height * 3))
    return width, height, rgb


def _chunks(data):
    """Each (kind, body) of a PNG's chunks, after the signature."""
    if data[:8] != SIGNATURE:
        raise ValueError('not a PNG')
    pos = 8
    while pos + 8 <= len(data):
        size, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        if len(body) != size:
            raise ValueError('a PNG chunk is cut short')
        if kind == b'IEND':
            return
        yield kind, body
        pos += 12 + size


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def unfilter(raw, height, stride, bpp):
    """The scanlines of RAW (each a filter byte, then STRIDE bytes) with their filters
    undone (PNG's None, Sub, Up, Average and Paeth): height * stride bytes."""
    out = bytearray(height * stride)
    prior = bytearray(stride)
    pos = 0
    for y in range(height):
        kind = raw[pos]
        line = bytearray(raw[pos + 1:pos + 1 + stride])
        if len(line) != stride:
            raise ValueError('the PNG data is cut short')
        pos += 1 + stride
        for i in range(stride):
            left = line[i - bpp] if i >= bpp else 0
            if kind == 1:
                line[i] = (line[i] + left) & 0xff
            elif kind == 2:
                line[i] = (line[i] + prior[i]) & 0xff
            elif kind == 3:
                line[i] = (line[i] + ((left + prior[i]) >> 1)) & 0xff
            elif kind == 4:
                upper_left = prior[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + _paeth(left, prior[i], upper_left)) & 0xff
            elif kind != 0:
                raise ValueError('PNG filter type %d' % kind)
        out[y * stride:(y + 1) * stride] = line
        prior = line
    return bytes(out)


def read_png(path):
    """The picture of an 8-bit, non-interlaced PNG (see the module comment)."""
    header, palette, compressed = None, b'', []
    for kind, body in _chunks(Path(path).read_bytes()):
        if kind == b'IHDR':
            header = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            palette = body
        elif kind == b'IDAT':
            compressed.append(body)
    if header is None:
        raise ValueError('%s: no IHDR' % path)
    width, height, depth, colour, _, _, interlace = header
    packed = colour in (0, 3) and depth in (1, 2, 4)
    if (depth != 8 and not packed) or colour not in CHANNELS or interlace != 0:
        raise ValueError('%s: depth %d, colour type %d, interlace %d: not read here' %
                         (path, depth, colour, interlace))
    bpp = CHANNELS[colour]
    stride = (width * bpp * depth + 7) // 8
    pixels = unfilter(zlib.decompress(b''.join(compressed)), height, stride, bpp)
    if packed:
        pixels = unpack(pixels, width, height, stride, depth)
        if colour == 0:  # a grey sample of DEPTH bits, scaled to 8
            pixels = bytes(v * 255 // ((1 << depth) - 1) for v in pixels)
    if colour == 2:
        return width, height, pixels
    if colour == 0:
        return width, height, bytes(v for v in pixels for _ in range(3))
    if colour == 6:
        rgb = bytearray(width * height * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = pixels[0::4], pixels[1::4], pixels[2::4]
        return width, height, bytes(rgb)
    if len(palette) < 3 * (max(pixels) + 1):
        raise ValueError('%s: an index past the palette' % path)
    return width, height, b''.join(palette[3 * i:3 * i + 3] for i in pixels)


def unpack(rows, width, height, stride, depth):
    """The samples of ROWS (each STRIDE bytes of DEPTH-bit samples, the first in the high
    bits), one byte each: width * height bytes."""
    out = bytearray()
    mask = (1 << depth) - 1
    for y in range(height):
        row = rows[y * stride:(y + 1) * stride]
        for x in range(width):
            bit = x * depth
            out.append((row[bit // 8] >> (8 - depth - bit % 8)) & mask)
    return bytes(out)


def content_box(width, height, rgb, margin):
    """(left, top, right, bottom), right and bottom exclusive: the smallest box holding
    every pixel that differs from the background (the bottom-right pixel's colour), grown
    by MARGIN on each side within the picture. A picture of one colour is kept whole."""
    background = rgb[-3:]
    left, top, right, bottom = width, height, 0, 0
    for y in range(height):
        row = rgb[y * width * 3:(y + 1) * width * 3]
        if row == background * width:
            continue
        top = min(top, y)
        bottom = y + 1
        xs = [x for x in range(width) if row[3 * x:3 * x + 3] != background]
        left = min(left, xs[0])
        right = max(right, xs[-1] + 1)
    if bottom == 0:
        return 0, 0, width, height
    return (max(0, left - margin), max(0, top - margin), min(width, right + margin),
            min(height, bottom + margin))


def crop(width, height, rgb, box):
    """The picture inside BOX (as content_box gives it)."""
    left, top, right, bottom = box
    rows = [rgb[(y * width + left) * 3:(y * width + right) * 3] for y in range(top, bottom)]
    return right - left, bottom - top, b''.join(rows)


def _chunk(kind, body):
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))


def palette_of(rgb):
    """The picture's colours in order of first use, or None past 256."""
    colours = {}
    for i in range(0, len(rgb), 3):
        colour = rgb[i:i + 3]
        if colour not in colours:
            if len(colours) == 256:
                return None
            colours[colour] = len(colours)
    return colours


def write_png(path, width, height, rgb):
    """Writes the picture as a PNG: indexed (colour type 3) when it has at most 256
    colours, which is exact, else RGB. Returns the colour type written."""
    colours = palette_of(rgb)
    if colours is not None:
        indices = bytes(colours[rgb[i:i + 3]] for i in range(0, len(rgb), 3))
        rows = b''.join(b'\x00' + indices[y * width:(y + 1) * width] for y in range(height))
        colour, extra = 3, _chunk(b'PLTE', b''.join(colours))
    else:
        rows = b''.join(b'\x00' + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
        colour, extra = 2, b''
    Path(path).write_bytes(
        SIGNATURE + _chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, colour, 0, 0, 0))
        + extra + _chunk(b'IDAT', zlib.compress(rows, 9)) + _chunk(b'IEND', b''))
    return colour


def find_optimizer(which=shutil.which, home=os.path.expanduser):
    """(name, executable) of the first optimizer in OPTIMIZERS found on PATH or in
    USER_BIN_DIRS, or None."""
    for name, _ in OPTIMIZERS:
        found = which(name)
        for directory in USER_BIN_DIRS:
            if found:
                break
            candidate = os.path.join(home(directory), name)
            if os.access(candidate, os.X_OK):
                found = candidate
        if found:
            return name, found
    return None


def optimize(path, optimizer, run=subprocess.run, fast=False):
    """Runs OPTIMIZER ((name, executable), from find_optimizer) on PATH in place, and
    checks the pixels are unchanged: (bytes before, bytes after). FAST uses oxipng's
    balanced compression instead of expensive Zopfli. Raises RuntimeError when
    the optimizer fails or changed what the picture shows."""
    name, exe = optimizer
    before_size = os.path.getsize(path)
    before = read_png(path)
    command = dict(OPTIMIZERS)[name](exe, str(path))
    if fast and name == 'oxipng':
        command = [exe, '-q', '-o', '2', '--strip', 'all', str(path)]
    done = run(command, capture_output=True, text=True)
    if done.returncode != 0:
        raise RuntimeError('%s failed on %s: %s' % (name, path, done.stderr.strip()))
    if read_png(path) != before:
        raise RuntimeError('%s changed the pixels of %s' % (name, path))
    return before_size, os.path.getsize(path)
