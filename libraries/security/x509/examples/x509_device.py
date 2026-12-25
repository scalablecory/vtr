"""Starts x509_device (the command given) twice in one folder: the second time it must be the
same device. Then its key is emptied."""
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)

    def run():
        done = subprocess.run(sys.argv[1:], cwd=folder, capture_output=True, text=True)
        print('$ x509_device\n' + done.stdout + done.stderr, end='')
        return done.stdout.splitlines()[:1]

    first = run()
    print('# the next day')
    print('# the same number' if run() == first else '# ANOTHER NUMBER')
    (folder / 'heating.key').write_bytes(b'')
    print('# heating.key is empty')
    run()
