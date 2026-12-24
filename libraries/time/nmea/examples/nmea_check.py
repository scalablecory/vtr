"""Gives nmea_check (the command given) what a port delivers when something is wrong, made
from walk.nmea, and prints what it says of each."""
import pathlib
import subprocess
import sys

WALK = (pathlib.Path(__file__).resolve().parent / 'walk.nmea').read_bytes()


def at_half_speed(sent):
    """The bytes that a port at 4800 baud makes of `sent` at 9600: a start bit, eight data
    bits from the lowest and a stop bit for each byte, every second one seen."""
    line = [1] * 4
    for byte in sent:
        line += [0] + [byte >> i & 1 for i in range(8)] + [1]
    line, out, i = line[::2] + [1] * 10, bytearray(), 0
    while i + 10 <= len(line):
        if line[i]:
            i += 1
            continue
        out.append(sum(bit << n for n, bit in enumerate(line[i + 1:i + 9])))
        i += 10
    return bytes(out)


lines = WALK.splitlines(keepends=True)
CASES = (
    ('a walk', WALK),
    ('indoors', b''.join(lines[:5])),
    ('wrong speed', at_half_speed(WALK)),
    ('loose cable', bytes(b for i, b in enumerate(WALK) if i % 210)),
    ('no cable', b''),
)
for name, sent in CASES:
    p = subprocess.run(sys.argv[1:], input=sent, capture_output=True, check=True)
    print('%-13s%s' % (name + ':', p.stdout.decode().strip()))
