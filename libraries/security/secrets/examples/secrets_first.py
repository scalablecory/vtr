"""Runs secrets_first (the command given) as a person does: twice, from two folders, and then with a
file that others can read, or that is empty."""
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
    kept = folder / 'garage' / 'garage.code'

    def run(started_in=folder):
        done = subprocess.run(sys.argv[1:], cwd=started_in, capture_output=True, text=True)
        said = done.stdout + done.stderr
        # Its folder is another one each time that this test runs.
        return done.returncode, re.sub(r'\S+[/\\]garage[/\\]garage\.code',
                                       '~/.local/share/garage/garage.code', said)

    status, first = run()
    if status != 0 or not re.fullmatch(r'I made .*\nType this .* phone: \d{12}\n', first):
        sys.exit('the first start: ' + first)
    if not kept.exists():
        sys.exit('the file is somewhere else')
    # So is the code.
    print('$ secrets_first\n' + re.sub(r'\d{12}', '482910375566', first), end='')
    print('# the next day')
    print('$ secrets_first\n' + run(kept.parent)[1].replace(first[-13:-1], '482910375566'), end='')

    kept.write_bytes(b'')
    print('# somebody empties the file')
    print('$ secrets_first\n' + run()[1], end='')
    if kept.read_bytes() != b'':
        sys.exit('it wrote over the file')
    kept.unlink()

    # Without a word unless it goes wrong, and on Linux only: the rights of the file.
    if not windows:
        run()
        kept.chmod(0o644)
        status, said = run()
        if status != 1 or 'chmod 600' not in said:
            sys.exit('a code that all can read: ' + said)
        kept.unlink()
        show_rights(sys.argv[1:], folder, kept)
