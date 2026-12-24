"""Runs wav_meter (the command given) on files it cannot read, and prints what it says."""
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as d:
    song = pathlib.Path(d) / 'song.wav'
    for content in (b'ID3\x04 an MP3 with the wrong name',
                    b'RIFF\x24\x00\x00\x00WAVEfmt \x10\x00'):
        song.write_bytes(content)
        p = subprocess.run([*sys.argv[1:], str(song)], capture_output=True, text=True)
        print('%s   (exit status %d)' % (p.stdout.strip(), p.returncode))
