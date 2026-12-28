"""Runs secrets_token (the command given) from a script, which gives the token on the standard
input: the first run, the next, a new token, and careless answers. A person at a terminal is in
the tests of secrets-linux and secrets-windows."""
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from watched import keep_in  # noqa: E402

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    keep_in(folder)
    kept = folder / 'weather' / 'weather.token'

    def run(typed, *arguments):
        done = subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, input=typed,
                              capture_output=True, check=False)
        said = (done.stdout + done.stderr).decode().replace('\r\n', '\n')
        # Its folder is another one each time that this test runs.
        said = re.sub(r'\S+[/\\]weather[/\\]weather\.token',
                      '~/.local/share/weather/weather.token', said)
        for line in typed.split(b'\n'):
            if line and line.decode('latin-1') in said:
                sys.exit('it shows the token')
        return said

    def show(typed, *arguments):
        command = ' '.join(['secrets_token', *arguments])
        if typed:
            command = "echo '%s' | %s" % (typed.decode().rstrip('\n'), command)
        print('$ ' + command + '\n' + run(typed, *arguments), end='')

    show(b'')
    show(b'\n')
    if kept.exists():
        sys.exit('it kept nothing as a token')
    show(b'k7-Regen-in-Oslo\n')
    show(b'')
    show(b'q2-Sonne\n', 'new')
    if kept.read_bytes() != b'q2-Sonne':
        sys.exit('the new token was not kept')
    show(b'\n', 'new')
    if kept.read_bytes() != b'q2-Sonne':
        sys.exit('the token is lost')

    # Without a word unless it goes wrong: what is no line of text is refused, and nothing changes.
    for careless in (b'\x1b[200~token\n', b'x' * 1025 + b'\n', b'a\0b\n', b''):
        if '\nasking' in '\n' + run(careless, 'new') or kept.read_bytes() != b'q2-Sonne':
            sys.exit('it took %r' % careless[:20])
