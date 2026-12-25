#!/usr/bin/env python3
"""Pipes a tone of 24 bits, much quieter than one step of 8 bits, through sample_pipe, in
pieces that end inside a sample, and shows how loud the tone still is."""
import math
import subprocess
import sys

PITCH = 0.0577  # radians a sample
COUNT = 60000


def run(pieces):
    """What comes out for `pieces` of bytes going in, the exit status and the complaint."""
    with subprocess.Popen(sys.argv[1:], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as program:
        out, complaint = program.communicate(b''.join(pieces), timeout=30)
    return out, program.returncode, complaint.decode().strip()


def loudness(samples):
    """The level of the tone in `samples`, in dB."""
    along = sum(s * math.sin(PITCH * n) for n, s in enumerate(samples))
    across = sum(s * math.cos(PITCH * n) for n, s in enumerate(samples))
    return 20 * math.log10(2 * math.hypot(along, across) / len(samples))


tone = [0.002 * math.sin(PITCH * n) for n in range(COUNT)]
sound = b''.join(round(s * 2**23).to_bytes(3, 'little', signed=True) for s in tone)
small, status, _ = run([sound])
print(f'in   {loudness(tone):.0f} dB in 24 bits')
print(f'out  {loudness([(b - 128) / 128 for b in small]):.0f} dB in 8 bits, {len(small)} samples, '
      f'exit status {status}')
print('one byte short: exit status %d, %s' % run([sound[:-1]])[1:])
