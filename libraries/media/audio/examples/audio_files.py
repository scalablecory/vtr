#!/usr/bin/env python3
"""Runs audio_voice or audio_concert (the command given) in a directory with the recording
that it wants, whole, at another sample rate and cut off, and shows what it says."""
import math
import pathlib
import struct
import subprocess
import sys
import tempfile


def recording(rate, missing=0):
    """Two seconds in 16 bits, mono: a tone of a voice over a rumble. The last `missing`
    bytes are cut off."""
    sound = b''.join(
        struct.pack('<h', round(32767 * (0.3 * math.sin(2 * math.pi * 220 * n / rate) +
                                         0.2 * math.sin(2 * math.pi * 12 * n / rate))))
        for n in range(2 * rate))
    form = struct.pack('<4sIHHIIHH', b'fmt ', 16, 1, 1, rate, 2 * rate, 2, 16)
    body = b'WAVE' + form + struct.pack('<4sI', b'data', len(sound)) + sound
    return (struct.pack('<4sI', b'RIFF', len(body)) + body)[:44 + len(sound) - missing]


FILES = (
    ('48000 samples a second', recording(48000)),
    ('11025 samples a second', recording(11025)),
    ('cut off', recording(48000, missing=48000)),
    ('no recording', None),
)

command = [str(pathlib.Path(sys.argv[1]).resolve()), *sys.argv[2:]]
for name, content in FILES:
    with tempfile.TemporaryDirectory() as directory:
        for song in ('talk.wav', 'concert.wav'):
            if content is not None:
                (pathlib.Path(directory) / song).write_bytes(content)
        p = subprocess.run(command, cwd=directory, capture_output=True, text=True, timeout=30,
                           check=False)
        print(f'{name}:')
        for line in p.stdout.splitlines():
            print(f'  {line}')
