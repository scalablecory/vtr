"""Plays recordings into a program's standard input, as a receiver on a serial port would:
nmea_play.py PROGRAM RECORDING...  The recordings are made up, their checksums are right."""
import pathlib
import subprocess
import sys

for name in sys.argv[2:]:
    recording = pathlib.Path(__file__).resolve().parent / name
    if len(sys.argv) > 3:
        print('%s:' % name, flush=True)
    with recording.open('rb') as f:
        subprocess.run([sys.argv[1]], stdin=f, check=True)
