"""Starts x509_device (the command given) twice, from two folders: the second time it must be the
same device. Then its key is emptied."""
import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from watched import keep_in, show_rights  # noqa: E402

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    keep_in(folder)
    key = folder / 'heating' / 'heating.key'

    def run(started_in=folder):
        done = subprocess.run(sys.argv[1:], cwd=started_in, capture_output=True, text=True)
        # The key's folder is another one each time that this test runs.
        print('$ x509_device\n' + re.sub(r'\S+[/\\]heating[/\\]heating\.key',
                                         '~/.local/share/heating/heating.key',
                                         done.stdout + done.stderr), end='')
        return done.stdout.splitlines()[:1]

    first = run()
    print('# the next day')
    print('# the same number' if run(key.parent) == first else '# ANOTHER NUMBER')
    whole = key.read_bytes()
    key.write_bytes(b'')
    print('# heating.key is empty')
    run()

    # Without a word unless it goes wrong: what it shows is the certificate, without the key in
    # front of it.
    shown = first[0].removeprefix('SHA-256').replace(':', '').strip().lower()
    if shown != hashlib.sha256(whole[32:]).hexdigest():
        sys.exit('it does not show its certificate: ' + first[0])

    # A key that was cut is none.
    key.write_bytes(whole[:20])
    cut = subprocess.run(sys.argv[1:], cwd=folder, capture_output=True, text=True)
    if cut.returncode != 1 or key.read_bytes() != whole[:20]:
        sys.exit('with a file that was cut: ' + cut.stdout + cut.stderr)

    # The same, on Linux: the key is its user's alone from its first moment.
    if sys.platform == 'linux' and not sys.argv[1].endswith('.exe'):
        key.unlink()
        show_rights(sys.argv[1:], folder, key)
