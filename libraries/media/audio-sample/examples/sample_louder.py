#!/usr/bin/env python3
"""Pipes six samples through sample_louder, whole and cut inside a sample, and shows them."""
import struct
import subprocess
import sys


def louder(pieces):
    """The samples that come out for `pieces` of bytes going in, and the exit status."""
    with subprocess.Popen(sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as program:
        for piece in pieces:
            program.stdin.write(piece)
            program.stdin.flush()
        out = program.communicate(timeout=30)[0]
    return struct.unpack(f'<{len(out) // 2}h', out), program.returncode


sound = struct.pack('<6h', 0, 100, -100, 12000, 20000, -20000)
print('in           ', *struct.unpack('<6h', sound))
print('out          ', *louder([sound])[0])
print('cut at byte 3', *louder([sound[:3], sound[3:]])[0])
print('one byte short: exit status', louder([sound[:-1]])[1])
