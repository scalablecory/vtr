#!/usr/bin/env python3
"""Runs core_example (the command given) on a whole picture, on half of one, and on what is
none."""
import pathlib
import struct
import subprocess
import sys
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402
from example_wav import COMMAND, folder, show  # noqa: E402


def png(width, height):
    """A white picture, as any program can open it."""
    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data +
                struct.pack('>I', zlib.crc32(kind + data)))
    row = b'\0' + b'\xff' * ((width + 7) // 8)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 1, 0, 0,
                                                              0, 0)) +
            chunk(b'IDAT', zlib.compress(row * height)) + chunk(b'IEND', b''))


with folder():
    pathlib.Path('cat.png').write_bytes(png(4032, 3024))
    pathlib.Path('half.png').write_bytes(png(4032, 3024)[:20])
    pathlib.Path('notes.txt').write_text('Milk, eggs, and a birthday present for Ada.\n')
    # A phone's own kind of PNG begins with another chunk, and the size is behind it.
    pathlib.Path('phone.png').write_bytes(png(8, 8)[:8] + struct.pack('>I', 4) + b'CgBI' +
                                          bytes(8) + png(8, 8)[8:])
    show('./core_example cat.png notes.txt half.png cta.png')
    # For a script: 0 when each picture has its size, and not when one has none.
    for name in ('cat.png', 'notes.txt', 'cta.png', 'phone.png'):
        status = subprocess.run(COMMAND + [name], stdout=subprocess.DEVNULL).returncode
        if (status == 0) != (name == 'cat.png'):
            sys.exit('%s: exit status %d' % (name, status))
    example_trouble.reports_lost_output(COMMAND + ['cat.png'])
