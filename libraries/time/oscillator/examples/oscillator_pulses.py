"""oscillator_pulses.py PROGRAM: gives the program a line for each pulse of a GPS receiver:
how far each of two made-up oscillators was from it, in picoseconds, or `-` when no pulse
came. The first is the better one until second 3000, when it begins to fail; at second 6000
one pulse is missing."""
import random
import subprocess
import sys

r = random.Random(3)
first = second = 0.0
lines = []
for t in range(8000):
    first += r.gauss(0, 20 if t < 3000 else 400)
    second += r.gauss(0, 60)
    lines.append('-' if t == 6000 else '%d %d' % (first, second))
subprocess.run([sys.argv[1]], input='\n'.join(lines).encode(), check=True)
for line in '1,5 2,5', '7 1 2', 'none':  # without a word unless one of these is taken
    refused = subprocess.run([sys.argv[1]], input=line.encode(), stdout=subprocess.DEVNULL)
    if refused.returncode != 1:
        sys.exit('it takes ' + line)
