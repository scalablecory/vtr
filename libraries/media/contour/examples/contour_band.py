#!/usr/bin/env python3
"""Runs contour_first (the command given) in a directory with a band.wav: a deep, a middle and
a high tone, with the deep one soft, then loud, and at a sample rate that Contour does not
take. Shows what the program says, and what became of each tone."""
import math
import pathlib
import struct
import subprocess
import sys
import tempfile


def recording(rate, bass):
    """Two seconds, one channel of 32-bit floats."""
    tones = ((60, bass), (1000, 0.05), (min(16000, 0.4 * rate), 0.05))
    samples = [sum(size * math.sin(2 * math.pi * hz * n / rate) for hz, size in tones)
               for n in range(2 * rate)]
    sound = struct.pack(f'<{len(samples)}f', *samples)
    form = struct.pack('<4sIHHIIHH', b'fmt ', 16, 3, 1, rate, 4 * rate, 4, 32)
    body = b'WAVE' + form + struct.pack('<4sI', b'data', len(sound)) + sound
    return struct.pack('<4sI', b'RIFF', len(body)) + body


def height(content, rate, hz):
    """How high the tone at `hz` stands in the second second."""
    at = content.index(b'data') + 8
    samples = struct.unpack_from(f'<{rate}f', content, at + 4 * rate)
    turn = 2 * math.pi * hz / rate
    return 2 / rate * math.hypot(
        sum(s * math.cos(turn * n) for n, s in enumerate(samples)),
        sum(s * math.sin(turn * n) for n, s in enumerate(samples)))


command = [str(pathlib.Path(sys.argv[1]).resolve()), *sys.argv[2:]]
for name, rate, bass in (('a soft bass', 48000, 0.02), ('a loud bass', 48000, 0.5),
                         ('8000 samples a second', 8000, 0.02)):
    before = recording(rate, bass)
    with tempfile.TemporaryDirectory() as directory:
        folder = pathlib.Path(directory)
        (folder / 'band.wav').write_bytes(before)
        p = subprocess.run(command, cwd=folder, capture_output=True, text=True, timeout=30,
                           check=False)
        print(f'{name}:')
        for line in p.stdout.splitlines():
            print(f'  {line}')
        if (folder / 'better.wav').exists():
            after = (folder / 'better.wav').read_bytes()
            grown = {hz: 20 * math.log10(height(after, rate, hz) / height(before, rate, hz))
                     for hz in (60, 1000, 16000)}
            print('  ' + ', '.join(f'{hz} Hz {db:+z.1f}' for hz, db in grown.items()) + ' dB')
