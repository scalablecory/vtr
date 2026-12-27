"""oscillator_room.py PROGRAM KIND...: gives the program the readings of a made-up watch
crystal, a line every ten minutes: the seconds since the start, how far the crystal's clock
is off, in seconds, and the temperature. `week` is a week indoors; `two` goes on for a
second one, and it gets cold; `cellar` is a week at one temperature."""
import math
import pathlib
import random
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

STEP, DAY = 600, 86400


def warmth(kind, t):
    """The temperature at a time: day and night, and the weather of the second week."""
    if kind == 'cellar':
        return 12.0
    weather = -9 * min(1, max(0, t / DAY - 7) / 2)
    return 17 + weather + 6 * math.sin(2 * math.pi * t / DAY) + 2 * math.sin(t / 50000)


def readings(kind):
    """A tuning-fork crystal: fastest at 25 C, slower by 0.035 ppm times the square of the
    distance from there, 8 ppm fast besides, 3 ppm a year faster with age, and never quite
    the same. The thermometer is good to a tenth of a degree."""
    r = random.Random(2)
    off, wander = 0.0, 0.0
    for t in range(0, (14 if kind == 'two' else 7) * DAY + 1, STEP):
        celsius = warmth(kind, t - STEP / 2)
        wander += r.gauss(0, 1e-9)
        rate = 8e-6 - 0.035e-6 * (celsius - 25) ** 2 + 3e-6 * t / (365 * DAY) + wander
        off += rate * STEP if t else 0
        yield '%d %.6f %.2f' % (t, off + r.gauss(0, 10e-6), celsius + r.gauss(0, 0.1))


for kind in sys.argv[2:]:
    if len(sys.argv) > 3:
        print('%s:' % kind, flush=True)
    given = '\n'.join(readings(kind)).encode()
    subprocess.run([sys.argv[1]], input=given, check=True)
    example_trouble.refuses([sys.argv[1]], b'', given + b'\n1300000 x 12\n')
    example_trouble.reports_lost_output([sys.argv[1]], given)
