#!/usr/bin/env python3
"""Writes the seeds of audio_chain_fuzz into the directory given (its corpus). The layout of
an input is at the top of audio_chain_fuzz.cpp."""
import pathlib
import struct
import sys

COMPRESSOR = bytes([48, 36, 36, 0, 12, 239])


def head(rate, channels):
    """A form and four settings: a peak, a steep high-pass, a compressor and a gain."""
    return bytes([rate, channels, 4, 8, 8, 130, 0, 20]) + COMPRESSOR + bytes([126])


def sound(frames, piece, *samples):
    """A step that plays: so many frames of five samples over and over."""
    five = (list(samples) * 5)[:5]
    return bytes([5, frames, piece]) + struct.pack('<5f', *five)


SEEDS = {
    'voice': head(3, 2) + sound(255, 1, .5, -.5) + bytes([0, 3, 1, 120, 120]) +
             sound(255, 37, .5, -.25, .1) * 8 + bytes([3, 100, 4, 120]) + sound(200, 99, .9),
    'any_bits': head(0, 8) + sound(200, 7, float('nan'), float('inf'), 3.4e38, -1e-45),
    'steps': head(5, 1) + bytes([1, 1, 200, 2]) + COMPRESSOR + sound(255, 64, 1, -1) +
             bytes([4, 0]) + sound(255, 63, 1),
    'refused': bytes([1, 9]) + bytes(20),
    'any_setting': b'\xff\xff' + struct.pack('>d', 44100.5) + bytes([1, 2, 0xff]) +
                   struct.pack('>d', 100.0) + bytes([8, 120, 0, 1]) + COMPRESSOR + bytes([120]) +
                   sound(9, 1, 1),
}

for name, content in SEEDS.items():
    (pathlib.Path(sys.argv[1]) / name).write_bytes(content)
