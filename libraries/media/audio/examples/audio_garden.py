#!/usr/bin/env python3
"""Runs audio_fade (the command given) in a directory with the two recordings that it wants,
and in one whose rain has too many channels, and shows what it says."""
import math
import pathlib
import random
import struct
import subprocess
import sys
import tempfile


def recording(rate, seconds, channels, value):
    """16 bits; `value` gives the sample for a time in seconds."""
    sound = b''.join(
        struct.pack('<h', round(32767 * value(n / rate))) * channels
        for n in range(int(rate * seconds)))
    form = struct.pack('<4sIHHIIHH', b'fmt ', 16, 1, channels, rate, 2 * channels * rate,
                       2 * channels, 16)
    body = b'WAVE' + form + struct.pack('<4sI', b'data', len(sound)) + sound
    return struct.pack('<4sI', b'RIFF', len(body)) + body


def rain(_):
    return drops.uniform(-0.25, 0.25)


def birds(t):
    return 0.9 * math.sin(2 * math.pi * (3000 + 600 * math.sin(40 * t)) * t) * (t % 0.5 < 0.2)


command = [str(pathlib.Path(sys.argv[1]).resolve()), *sys.argv[2:]]
for name, channels in (('rain at 44100 samples a second, birds at 48000', 1),
                       ('rain for six loudspeakers', 6)):
    drops = random.Random(1)
    with tempfile.TemporaryDirectory() as directory:
        folder = pathlib.Path(directory)
        (folder / 'rain.wav').write_bytes(recording(44100, 1.5, channels, rain))
        (folder / 'birds.wav').write_bytes(recording(48000, 12, 2, birds))
        p = subprocess.run(command, cwd=folder, capture_output=True, text=True, timeout=30,
                           check=False)
        print(f'{name}:')
        for line in p.stdout.splitlines():
            print(f'  {line}')
