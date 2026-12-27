"""stability_clocks.py PROGRAM KIND...: gives the program the readings of made-up clocks, a
line each second, in nanoseconds. `day`, `short` and `holes` are a crystal against a GPS
receiver: a day, 25 minutes of it, and the day with 40 seconds missing ("-") and one reading
50 us wrong. `three` is a receiver and two crystals, all read by one counter."""
import pathlib
import random
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

DAY = 86400


def receiver(seed):
    """A GPS receiver: some 30 ns off, anew each second, and no further after a day."""
    r = random.Random(seed)
    return [r.gauss(0, 30) for _ in range(DAY)]


def crystal(seed, jitter, wander):
    """A crystal oscillator: a rate that is off, jitters, and wanders."""
    r = random.Random(seed)
    time, rate, out = 0.0, r.uniform(-40, 40), []
    for _ in range(DAY):
        rate += r.gauss(0, wander)
        time += rate + r.gauss(0, jitter)
        out.append(time)
    return out


def difference(a, b):
    return [x - y for x, y in zip(a, b)]


def readings(kind):
    """The columns of numbers that the example reads."""
    if kind == 'three':
        # The counter is a poor clock itself. It reads the three at the same instants.
        counter = crystal(9, 5, 0.05)
        return [difference(c, counter)
                for c in (receiver(1), crystal(2, 0.5, 0.006), crystal(3, 5, 0.004))]
    day = difference(crystal(2, 0.5, 0.006), receiver(1))
    if kind == 'short':
        return [day[:1500]]
    if kind == 'holes':
        day[40000] += 50000
        day[62000:62040] = [None] * 40
    return [day]


for kind in sys.argv[2:]:
    if len(sys.argv) > 3:
        print('%s:' % kind, flush=True)
    lines = '\n'.join(' '.join('-' if x is None else '%d' % round(x) for x in row)
                      for row in zip(*readings(kind)))
    subprocess.run([sys.argv[1]], input=lines.encode(), check=True)
if 'three' in sys.argv[2:]:
    example_trouble.refuses([sys.argv[1]], b'1 2 3\n4 x 6\n7 8 9\n')
example_trouble.reports_lost_output([sys.argv[1]], b'1 2 3\n' * 5)
