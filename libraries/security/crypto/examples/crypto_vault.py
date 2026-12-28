"""Runs crypto_vault (the command given) from a script, which gives the passphrase and the note on
the standard input: a vault is made, read and added to, from two folders and by two at once, and
then it is typed into carelessly, damaged, and brought back while a new one is made. A person at a
terminal is in the tests of secrets-linux and secrets-windows."""
import pathlib
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from watched import keep_in  # noqa: E402

WORDS = b'four blue herons at noon\n'

with tempfile.TemporaryDirectory() as name:
    top = pathlib.Path(name)
    keep_in(top)
    kept = top / 'crypto_vault' / 'notes.vault'
    here, there = top / 'here', top / 'there'
    here.mkdir()
    there.mkdir()

    def run(typed, *arguments, folder=here):
        """What it said, and its status. Its passphrase is never in it."""
        done = subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, input=typed,
                              capture_output=True, check=False)
        said = (done.stdout + done.stderr).decode().replace('\r\n', '\n')
        if 'herons' in said:
            sys.exit('it shows the passphrase')
        # Its folder is another one each time that this test runs.
        return re.sub(r'\S+[/\\]crypto_vault[/\\]notes\.vault',
                      '~/.local/share/crypto_vault/notes.vault', said), done.returncode

    def show(typed, *arguments, **options):
        print('$ ' + ' '.join(['crypto_vault', *arguments]))
        print(run(typed, *arguments, **options)[0], end='')

    show(b'')
    show(WORDS + b'the spare key is under the third pot\n', 'add')
    print('# from another folder')
    show(WORDS + b'the safe: 31-4-15\n', 'add', folder=there)
    show(WORDS)
    print('# a slip of the finger')
    show(b'four blue heron at noon\n')
    whole = kept.read_bytes()
    if b'pot' in whole or list(here.iterdir()) or list(there.iterdir()):
        sys.exit('a note can be read without the passphrase, or lies in another place')

    print('# one byte of the notes is changed on the disk')
    kept.write_bytes(whole[:-1] + bytes([whole[-1] ^ 1]))
    show(WORDS)
    print('# the file is empty')
    kept.write_bytes(b'')
    show(WORDS + b'a new note\n', 'add')
    if kept.read_bytes():
        sys.exit('it made a new vault over one that was lost')
    kept.write_bytes(whole)

    print('# while another window waits for its passphrase')
    # The first has the lock from some moment on. Until then the second is let in, finds no
    # passphrase and changes nothing, or it is the first that is sent away; then both start again.
    for _ in range(50):
        with subprocess.Popen(sys.argv[1:] + ['add'], cwd=here, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE) as first:
            time.sleep(0.2)
            said, _ = run(b'', 'add', folder=there)
            first.communicate(WORDS + b'the boat leaves at 6\n')
        if 'another window' in said:
            break
        kept.write_bytes(whole)
    print('$ crypto_vault add\n' + said, end='')
    if first.returncode != 0 or run(WORDS)[0].count('\n') != 3:
        sys.exit('the note of the first is lost')

    # Without a word unless it goes wrong: what is no answer changes nothing. Each whose passphrase
    # is right takes 4 s in a build that is not optimized, so there are few of them.
    whole = kept.read_bytes()
    for typed in (b'', b'\n', WORDS + b'\n', b'\x1b[D' + WORDS,
                  b'x' * 1025 + b'\n', WORDS + b'x' * 1025 + b'\n'):
        said, status = run(typed, 'add')
        if status != 1 or not said or kept.read_bytes() != whole:
            sys.exit('it took %r: %s' % (typed[-20:], said))
    if run(b'', 'add', 'my note')[1] != 2 or run(b'', 'show')[1] != 2:
        sys.exit('it took a word that it does not know')
    # A vault that comes back, from a backup or another computer, while a new one is made. A program
    # that is slow to start finds it at once; then both start again.
    for _ in range(50):
        kept.unlink()
        with subprocess.Popen(sys.argv[1:] + ['add'], cwd=here, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE) as late:
            time.sleep(0.2)
            kept.write_bytes(whole)
            heard = late.communicate(b'other words\na new note\n')[0]
        if kept.read_bytes() != whole or late.returncode != 1:
            sys.exit('it made a new vault over the one that came back')
        if b'is there already' in heard:
            break
    else:
        sys.exit('no vault came back in time')
    # A link to a stick that is not plugged in. Windows lets few users make one, and one that Linux
    # made on its disk leads it nowhere: `add` cannot even lock that.
    kept.unlink()
    away = top / 'stick' / 'notes.vault'
    try:
        kept.symlink_to(away)
    except OSError:
        kept.write_bytes(whole)
    else:
        for typed, arguments in ((WORDS + b'a new note\n', ['add']), (WORDS, [])):
            away.parent.mkdir(exist_ok=True)
            said, status = run(typed, *arguments)
            if (status != 1 or away.exists() or
                    not re.search('not there now|cannot take turns|cannot be read', said)):
                sys.exit('a link to nothing is no vault that is there: ' + said)
    kept.unlink()
    for typed in (b'', b'\n', WORDS):
        if run(typed, 'add')[1] != 1 or kept.exists():
            sys.exit('it made a vault with %r' % typed)
