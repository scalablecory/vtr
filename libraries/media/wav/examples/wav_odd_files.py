"""Runs wav_meter (the command given) on files that are not what they should be, and prints
what it says of each and its exit status."""
import pathlib
import struct
import subprocess
import sys
import tempfile


def wav(sound, tag=1, missing=0):
    """A mono 8 kHz file of 16-bit samples, its last `missing` bytes cut off. The format tag 1
    is PCM, 2 a compressed format."""
    form = struct.pack('<4sIHHIIHH', b'fmt ', 16, tag, 1, 8000, 16000, 2, 16)
    body = b'WAVE' + form + struct.pack('<4sI', b'data', len(sound)) + sound
    return (struct.pack('<4sI', b'RIFF', len(body)) + body)[:44 + len(sound) - missing]


FILES = (
    ('an MP3, misnamed', b'ID3\x04 and so on, no RIFF'),
    ('compressed', wav(bytes(800), tag=2)),
    ('header cut off', wav(b'', missing=20)),
    ('sound cut off', wav(bytes(8000), missing=3000)),
    ('silence', wav(bytes(8000))),
    ('nothing in it', wav(b'')),
)

with tempfile.TemporaryDirectory() as d:
    song = pathlib.Path(d) / 'song.wav'
    for name, content in FILES:
        song.write_bytes(content)
        p = subprocess.run([*sys.argv[1:], str(song)], capture_output=True, text=True)
        print('%-17s %d  %s' % (name + ':', p.returncode, p.stdout.splitlines()[-1]))
    if pathlib.Path('/dev/full').exists() and not sys.argv[1].endswith('.exe'):
        with open('/dev/full', 'wb') as full:  # numbers that nobody got are a failure
            p = subprocess.run([*sys.argv[1:], str(song)], stdout=full, stderr=subprocess.PIPE)
        if p.returncode != 1 or not p.stderr:
            sys.exit('output to a full disk: status %d' % p.returncode)
