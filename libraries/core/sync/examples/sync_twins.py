"""Gives sync_twins (the command given) a folder with a photo that is there twice and a file
that nobody can open."""
import os
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as folder:
    photos = pathlib.Path(folder)
    # As long as many pieces of the reader; garden differs from beach in its last bytes.
    beach, garden = b'sand' * 100_000, b'sand' * 99_999 + b'tree'
    for name, content in (('beach.jpg', beach), ('beach-copy.jpg', beach),
                          ('garden.jpg', garden), ('empty.jpg', b'')):
        (photos / name).write_bytes(content)
    os.symlink(photos / 'gone.jpg', photos / 'old.jpg')
    found = subprocess.run([*sys.argv[1:], folder], capture_output=True, text=True)
# Which of the two is met first, and the order of the lines, is the threads'.
*lines, last = found.stdout.splitlines()
for line in sorted(lines):
    print(line.replace('beach.jpg is beach-copy.jpg', 'beach-copy.jpg is beach.jpg'))
print(last)
sys.exit(found.returncode)
