"""Plays a recording into a program's standard input, as the board on a serial port would:
hatproto_play.py PROGRAM RECORDING.  The recording is made up, its checksums are right but
for the line that is there to be wrong."""
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

recording = pathlib.Path(__file__).resolve().parent / sys.argv[2]
with recording.open('rb') as f:
    subprocess.run([sys.argv[1]], stdin=f, check=True)
example_trouble.reports_lost_output([sys.argv[1]], recording.read_bytes())
