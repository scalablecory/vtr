"""Runs secrets_key (the command given) as a person does: before it has a key, from two folders, and
then with a file that is empty, or that others can read, until the message's mend is typed."""
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from watched import keep_in, show_rights  # noqa: E402

windows = sys.argv[1].endswith('.exe') or sys.platform == 'win32'

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    keep_in(folder)
    kept = folder / 'greenhouse' / 'greenhouse.key'

    def run(*arguments, started_in=folder):
        done = subprocess.run(sys.argv[1:] + list(arguments), cwd=started_in, capture_output=True,
                              text=True, check=False)
        # Its folder is another one each time that this test runs.
        return done.returncode, re.sub(r'\S+[/\\]greenhouse[/\\]greenhouse\.key',
                                       '~/.local/share/greenhouse/greenhouse.key',
                                       done.stdout + done.stderr)

    def show(said, *arguments):
        # The key is another one each time, and so is what is made with it.
        print('$ ' + ' '.join(['secrets_key', *arguments]))
        print(re.sub(r'\b([0-9a-f]{12})[0-9a-f]{20,}\b', '5f0c81d7a94e...', said), end='')

    status, said = run()
    show(said)
    if status != 1 or kept.exists():
        sys.exit('it made a key for whoever only reads one')
    status, first = run('21.5')
    show(first, '21.5')
    if status != 0 or not re.fullmatch(r'I made .*\n21\.5 [0-9a-f]{128}\n', first):
        sys.exit('the first reading: ' + first)
    print('# the next day, from another folder')
    status, again = run('21.5', started_in=kept.parent)
    show(again, '21.5')
    if status != 0 or again != first.split('\n', 1)[1]:
        sys.exit('it signs with another key')
    status, public = run()
    show(public)
    if status != 0 or not re.fullmatch(r'my public key is [0-9a-f]{64}\n', public):
        sys.exit('the public key: ' + public)

    # Without a word unless it goes wrong, and on Linux only: the mend that the message names. On
    # Windows a test of secrets-windows types it.
    whole = kept.read_bytes()
    if not windows:
        kept.chmod(0o644)
        for arguments in ([], ['21.5']):
            status, said = run(*arguments)
            if status != 1 or 'chmod 600 FILE' not in said:
                sys.exit('a key that all can read: ' + said)
        subprocess.run(['chmod', '600', str(kept)], check=True)
        if run() != (0, public) or kept.read_bytes() != whole:
            sys.exit('the mend does not help')

    kept.write_bytes(b'')
    print('# somebody empties the file')
    show(run('21.5')[1], '21.5')
    if kept.read_bytes() != b'':
        sys.exit('it wrote over the file')
    kept.unlink()
    if not windows:
        show_rights(sys.argv[1:] + ['21.5'], folder, kept)
