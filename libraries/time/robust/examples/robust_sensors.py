"""robust_sensors.py PROGRAM KIND: gives the program the readings of a made-up sensor, a
number on each line. `freezer` is a thermometer in a freezer, a reading each minute of a
day, in degrees; its cable is loose, and it says 85 degrees after it lost power and -127
when it does not answer. `pages` is how long 100000 web pages took, in
milliseconds."""
import math
import pathlib
import random
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

r = random.Random(7)
if sys.argv[2] == 'freezer':
    lines = []
    for minute in range(1440):
        cooling = 60 * math.sin(2 * math.pi * minute / 45)  # the compressor, on and off
        lines.append(round(-1800 + cooling + r.gauss(0, 8)) / 100)
    for minute in (200, 640, 641, 642, 643, 1100):
        lines[minute] = 85
    lines[900] = -127
else:
    lines = [round(20 * r.lognormvariate(0, 0.6) + (300 if r.random() < 0.02 else 0), 3)
             for _ in range(100000)]
subprocess.run([sys.argv[1]], input='\n'.join(map(str, lines)).encode(), check=True)
example_trouble.refuses([sys.argv[1]], b'', b'20.5\nx\n21\n')
example_trouble.reports_lost_output([sys.argv[1]], b'20.5\n21\n')
