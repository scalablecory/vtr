"""Starts x509_device (the command given) twice in one folder: the second time it must be the
same device. Then its key is emptied."""
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from watched import show_rights  # noqa: E402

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

    # Without a word unless it goes wrong, and on Linux: the key is its user's alone from its
    # first moment, and a first start that failed (each time it leaves a certificate without a
    # key) is not in the way of the next one.
    if sys.platform == 'linux' and not sys.argv[1].endswith('.exe'):
        (folder / 'heating.key').unlink()
        show_rights(sys.argv[1:], folder, folder / 'heating.key')
        again = subprocess.run(sys.argv[1:], cwd=folder, capture_output=True, text=True)
        if again.returncode != 0:
            sys.exit('after a first start that failed: ' + again.stderr)
