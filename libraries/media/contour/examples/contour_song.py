#!/usr/bin/env python3
"""Runs contour_listen (the command given) by itself, and then with a song.wav in stereo that is
quiet for three seconds and almost at full scale after them. Shows what the program says."""
import math
import pathlib
import struct
import subprocess
import sys
import tempfile

RATE = 44100


def song():
    """Fifteen seconds in 16 bits: a bass of 60 Hz under a chord."""
    sound = bytearray()
    for n in range(15 * RATE):
        t = n / RATE
        size = 0.02 if t < 3 else 0.9
        bass, chord = math.sin(377 * t), math.sin(2764 * t) + math.sin(4142 * t)
        left, right = size * (0.6 * bass + 0.2 * chord), size * (0.6 * bass - 0.2 * chord)
        sound += struct.pack('<hh', round(32767 * left), round(32767 * right))
    form = struct.pack('<4sIHHIIHH', b'fmt ', 16, 1, 2, RATE, 4 * RATE, 4, 16)
    body = b'WAVE' + form + struct.pack('<4sI', b'data', len(sound)) + bytes(sound)
    return struct.pack('<4sI', b'RIFF', len(body)) + body


program = str(pathlib.Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory() as directory:
    folder = pathlib.Path(directory)
    (folder / 'song.wav').write_bytes(song())
    for words in ([], ['song.wav', '4'], ['song.wav', '60'], ['none.wav']):
        p = subprocess.run([program, *words], cwd=folder, capture_output=True, text=True,
                           timeout=30, check=False)
        print(' '.join(['contour_listen', *words]) + ':')
        for line in p.stdout.splitlines():
            print(f'  {line}')
        if (folder / 'contour.wav').exists():
            size = (folder / 'contour.wav').stat().st_size
            print(f'  contour.wav has {size} bytes')
            (folder / 'contour.wav').unlink()
