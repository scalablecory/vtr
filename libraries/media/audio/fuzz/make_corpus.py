#!/usr/bin/env python3
"""make_corpus.py chain|rate|room DIR writes the seeds of audio_chain_fuzz, audio_rate_fuzz or
audio_room_fuzz into DIR, their corpus. The layout of an input is at the top of each .cpp file."""
import math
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


def loud(count):
    """A tone that a limiter has to turn down."""
    return struct.pack(f'<{count}f', *(3 * math.sin(.3 * i) for i in range(count)))


def any_rate(rate):
    """The eight bytes of a rate that is none of the usual ones."""
    return b'\xff' + struct.pack('>d', rate)


RATE = {
    'song': bytes([5, 6, 1, 99, 47, 1, 3]) + loud(700),
    'same_rate': bytes([6, 6, 0, 6, 4, 20, 0]) + loud(300),
    'no_limiter': bytes([6, 0, 1, 159, 9, 0, 0]) + loud(200),
    'widest': any_rate(1) + any_rate(256) + bytes([0, 0, 255, 0, 0]) + loud(17),
    'no_memory': any_rate(1000) + any_rate(256000) + bytes([0, 9, 9, 0, 99]) + loud(500),
    'no_numbers': bytes([5, 6, 0, 20, 20, 1, 0]) + struct.pack(
        '<5f', math.nan, math.inf, -math.inf, 3.4e38, -3.4e38) * 30,
    'refused': any_rate(math.nan) + bytes([6, 0, 0, 0, 0, 0]) + loud(9),
    'nothing': bytes([5, 6, 0, 0, 0, 0, 0]),
}
CHAIN = {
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


def noise(loud, times=1):
    """Steps of 4081 frames each, about four seconds."""
    return bytes([5, 255, 37, loud]) * times


ROOM = {
    'full': bytes([0, 0, 144]) + noise(235, 3) + bytes([0, 60]) + noise(235, 3),
    'remembers': bytes([1, 0, 144]) + noise(190, 17) + noise(0) + noise(190) + noise(225, 2),
    'kept': bytes([1, 40, 144]) + noise(150, 2) + noise(230, 3) + bytes([0, 200]) + noise(230),
    'sinks': bytes([2, 0, 144]) + noise(235, 4) + noise(0) + noise(200) + bytes([2]) + noise(235),
    'gives_way': bytes([3, 0, 144]) + noise(235, 3) + bytes([0, 90]) + noise(235, 2) + noise(0) +
                 noise(200),
    'chosen': bytes([0, 0, 200]) + b''.join(
        noise(240, 2) + bytes([1, way, 0]) for way in (1, 2, 3, 4, 3, 0)) + noise(99),
}

for name, content in {'chain': CHAIN, 'rate': RATE, 'room': ROOM}[sys.argv[1]].items():
    (pathlib.Path(sys.argv[2]) / name).write_bytes(content)
