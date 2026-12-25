#!/usr/bin/env python3
"""Runs meter_match (the command given) in directories with the two songs that it wants, and
shows what it says of them and of what it has written."""
import math
import pathlib
import struct
import subprocess
import sys
import tempfile


def song(size, seconds=3, clap=0):
    """A chord in 16 bits, stereo, with a clap of the size `clap` in the middle."""
    rate = 48000
    frames = []
    for n in range(int(seconds * rate)):
        t = n / rate
        value = size * (math.sin(2 * math.pi * 220 * t) + math.sin(2 * math.pi * 330 * t)) / 2
        since = t - seconds / 2
        if 0 <= since < 0.004:
            value += clap * math.sin(2 * math.pi * 1000 * since)
        frames.append(struct.pack('<hh', *[round(32767 * max(-1, min(1, value)))] * 2))
    sound = b''.join(frames)
    form = struct.pack('<4sIHHIIHH', b'fmt ', 16, 1, 2, rate, 4 * rate, 4, 16)
    body = b'WAVE' + form + struct.pack('<4sI', b'data', len(sound)) + sound
    return struct.pack('<4sI', b'RIFF', len(body)) + body


PAIRS = (
    ('a loud one and a quiet one', song(0.9), song(0.09)),
    ('a quiet one with a clap, and one of 0.3 seconds', song(0.03, clap=0.6), song(0.5, 0.3)),
)

command = [str(pathlib.Path(sys.argv[1]).resolve()), *sys.argv[2:]]
for name, first, second in PAIRS:
    with tempfile.TemporaryDirectory() as directory:
        folder = pathlib.Path(directory)
        for turn in ('before', 'after'):
            (folder / 'first.wav').write_bytes(first)
            (folder / 'second.wav').write_bytes(second)
            p = subprocess.run(command, cwd=directory, capture_output=True, text=True, timeout=30,
                               check=False)
            print(f'{name}, {turn}:')
            for line in p.stdout.splitlines():
                print(f'  {line}')
            first = (folder / 'first-even.wav').read_bytes()
            if (folder / 'second-even.wav').exists():
                second = (folder / 'second-even.wav').read_bytes()
