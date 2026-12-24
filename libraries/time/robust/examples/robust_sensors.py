"""robust_sensors.py PROGRAM KIND: gives the program the readings of a made-up sensor, a
number on each line. `freezer` is a thermometer in a freezer, a reading each minute of a
day, in hundredths of a degree; its cable is loose, and it says 85 degrees after it lost
power and -127 when it does not answer. `pages` is how long 100000 web pages took, in
milliseconds."""
import math
import random
import subprocess
import sys

r = random.Random(7)
if sys.argv[2] == 'freezer':
    lines = []
    for minute in range(1440):
        cooling = 60 * math.sin(2 * math.pi * minute / 45)  # the compressor, on and off
        lines.append(round(-1800 + cooling + r.gauss(0, 8)))
    for minute in (200, 640, 641, 642, 643, 1100):
        lines[minute] = 8500
    lines[900] = -12700
else:
    lines = [round(20 * r.lognormvariate(0, 0.6) + (300 if r.random() < 0.02 else 0), 3)
             for _ in range(100000)]
subprocess.run([sys.argv[1]], input='\n'.join(map(str, lines)).encode(), check=True)
