"""An animated GIF (GIF89a) of a screen's frames, exact to the pixel, for hello-web's event log
(tools/screenshots/screenshots.py). No color reduction: when every frame's colors together are at
most 256 (the text grid's fixed palette is a handful) they are the global color table; past that
(the zoned display's anti-aliased shapes) each frame carries a local color table of the colors of
the rectangle it stores, which must be at most 256. Each
frame after the first stores only the rectangle that changed since the one before, drawn over it
(disposal 1, "do not dispose"), LZW-coded; a frame that changed nothing lengthens the one before
instead. The animation loops forever (the NETSCAPE2.0 extension).

Pictures are (width, height, rgb), as in png.py.
"""
from array import array
import struct


def palette_of(pictures, limit=256):
    """{color: index} of every color of PICTURES in order of first use; a ValueError past
    LIMIT (None: no limit; encode then gives each frame a table of its own)."""
    colors = {}
    for _, _, rgb in pictures:
        for i in range(0, len(rgb), 3):
            color = rgb[i:i + 3]
            if color not in colors:
                if len(colors) == limit:
                    raise ValueError('more than %d colors: not written without reduction'
                                     % limit)
                colors[color] = len(colors)
    return colors


def changed_box(width, height, before, after):
    """(left, top, right, bottom), right and bottom exclusive, of the pixels of AFTER
    (an index per pixel) that differ from BEFORE; None when none does."""
    rows = [y for y in range(height)
            if before[y * width:(y + 1) * width] != after[y * width:(y + 1) * width]]
    if not rows:
        return None
    left, right = width, 0
    for y in rows:
        old, new = before[y * width:(y + 1) * width], after[y * width:(y + 1) * width]
        xs = [x for x in range(width) if old[x] != new[x]]
        left, right = min(left, xs[0]), max(right, xs[-1] + 1)
    return left, rows[0], right, rows[-1] + 1


def lzw(indices, min_size):
    """INDICES (each under 1 << MIN_SIZE) LZW-coded as a GIF image's data (GIF89a
    appendix F): codes from MIN_SIZE + 1 bits, a clear code first and when the table is
    full at 4096 codes, the end code last, packed from the least significant bit."""
    clear, end = 1 << min_size, (1 << min_size) + 1
    out, acc, held = bytearray(), 0, 0

    def emit(code, size):
        nonlocal acc, held
        acc |= code << held
        held += size
        while held >= 8:
            out.append(acc & 0xff)
            acc >>= 8
            held -= 8

    size, table, next_code = min_size + 1, {}, end + 1
    emit(clear, size)
    prefix = None
    for k in indices:
        if prefix is None:
            prefix = k
            continue
        code = table.get((prefix, k))
        if code is not None:
            prefix = code
            continue
        emit(prefix, size)
        if next_code < 4096:
            table[(prefix, k)] = next_code
            # The decoder adds this code one code later; it reads wider codes once the
            # code it adds no longer fits (the GIF's deferred size change).
            if next_code == 1 << size:
                size += 1
            next_code += 1
        else:
            emit(clear, size)
            size, table, next_code = min_size + 1, {}, end + 1
        prefix = k
    if prefix is not None:
        emit(prefix, size)
    emit(end, size)
    if held:
        out.append(acc & 0xff)
    return bytes(out)


def sub_blocks(data):
    """DATA as GIF data sub-blocks (each a size byte, up to 255 bytes), then the 0 block."""
    return b''.join(bytes([len(data[i:i + 255])]) + data[i:i + 255]
                    for i in range(0, len(data), 255)) + b'\x00'


def frames_of(pictures, delays_cs, idle_caps_cs):
    """The pictures as [(indices, delay in centiseconds)], each picture's DELAYS_CS its
    display time; a picture equal to the one before is dropped and its delay added to the
    one before, up to that picture's IDLE_CAPS_CS (so a long wait plays shorter than it
    took). The palette with them: past 256 colors the indices are 16-bit, for encode's local
    tables."""
    colors = palette_of(pictures, None)
    frames = []
    pack = bytes if len(colors) <= 256 else (lambda values: array('H', values))
    for (_, _, rgb), delay, cap in zip(pictures, delays_cs, idle_caps_cs):
        indices = pack(colors[rgb[i:i + 3]] for i in range(0, len(rgb), 3))
        if frames and frames[-1][0] == indices:
            frames[-1][1] = min(cap, frames[-1][1] + delay)
        else:
            frames.append([indices, delay])
    return colors, [(indices, delay) for indices, delay in frames]


def encode(width, height, colors, frames):
    """The GIF of FRAMES ([(indices, delay_cs)], every one WIDTH x HEIGHT) in the colors
    COLORS ({rgb: index}), each after the first as the rectangle changed since the one
    before. Past 256 colors, each frame has a local color table of its rectangle's colors (a
    ValueError when one has more than 256) and there is no global table."""
    order = sorted(colors, key=colors.get)
    local = len(colors) > 256
    bits = max(1, (min(len(colors), 256) - 1).bit_length())
    if local:
        out = [b'GIF89a', struct.pack('<HHBBB', width, height, 0x70, 0, 0)]
    else:
        table = b''.join(order).ljust(3 << bits, b'\x00')
        out = [b'GIF89a', struct.pack('<HHBBB', width, height, 0x80 | 0x70 | (bits - 1), 0, 0),
               table]
    out.append(b'\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00')
    min_size = max(2, bits)
    before = None
    for indices, delay in frames:
        box = (0, 0, width, height) if before is None else \
            changed_box(width, height, before, indices)
        if box is None:  # unchanged: a 1x1 frame keeps the delay (frames_of merges these)
            box = (0, 0, 1, 1)
        left, top, right, bottom = box
        rows = [indices[y * width + left:y * width + right] for y in range(top, bottom)]
        out.append(b'\x21\xf9\x04' + struct.pack('<BHB', 1 << 2, delay, 0) + b'\x00')
        if local:
            used = {}
            for row in rows:
                for k in row:
                    used.setdefault(k, len(used))
            if len(used) > 256:
                raise ValueError('a frame of more than 256 colors: not written without '
                                 'reduction')
            frame_bits = max(1, (len(used) - 1).bit_length())
            crop = bytes(used[k] for row in rows for k in row)
            out.append(b'\x2c' + struct.pack('<HHHHB', left, top, right - left, bottom - top,
                                             0x80 | (frame_bits - 1)))
            out.append(b''.join(order[k] for k in used).ljust(3 << frame_bits, b'\x00'))
            frame_min = max(2, frame_bits)
            out.append(bytes([frame_min]) + sub_blocks(lzw(crop, frame_min)))
        else:
            crop = b''.join(rows)
            out.append(b'\x2c' + struct.pack('<HHHHB', left, top, right - left, bottom - top,
                                             0))
            out.append(bytes([min_size]) + sub_blocks(lzw(crop, min_size)))
        before = indices
    out.append(b'\x3b')
    return b''.join(out)
