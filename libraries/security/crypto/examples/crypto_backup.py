"""Runs crypto_backup (the command given): a letter is locked, lost and brought back, and then
its box, its name and the key are changed."""
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
from watched import keep_in, show_rights  # noqa: E402

with tempfile.TemporaryDirectory() as name:
    top = pathlib.Path(name)
    keep_in(top)
    folder = top / 'work'
    folder.mkdir()
    letter, key = folder / 'letter.txt', top / 'crypto_backup' / 'backup.key'

    def run(*arguments):
        done = subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, capture_output=True,
                              text=True)
        print('$ crypto_backup', *arguments)
        # The key's folder is another one each time that this test runs.
        print(re.sub(r'\S+[/\\]crypto_backup[/\\]backup\.key',
                     '~/.local/share/crypto_backup/backup.key', done.stdout + done.stderr), end='')

    letter.write_bytes(b'We meet at 8.')
    run('lock', 'letter.txt')
    letter.unlink()
    run('open', 'letter.txt')
    print('$ cat letter.txt\n' + letter.read_text())

    box = (folder / 'letter.txt.locked').read_bytes()
    letter.unlink()
    (folder / 'will.txt.locked').write_bytes(box)
    print('# somebody calls the box will.txt.locked')
    run('open', 'will.txt')
    (folder / 'letter.txt.locked').write_bytes(box[:20] + bytes([box[20] ^ 1]) + box[21:])
    print('# somebody changes one bit of letter.txt.locked')
    run('open', 'letter.txt')
    key.write_bytes(b'')
    print('# backup.key is empty')
    run('open', 'letter.txt')

    # Without a word unless it goes wrong: a box in another folder, by another path, still
    # opens, and the key is not locked into a box that only it opens.
    key.unlink()

    def status(*arguments, start=folder):
        return subprocess.run(sys.argv[1:] + list(arguments), cwd=start, check=False,
                              stdout=subprocess.DEVNULL).returncode

    # A slip in the name makes no key, nor does a box without its key.
    if status('lock', 'no such file') != 1 or status('open', 'letter.txt') != 1 or key.exists():
        sys.exit('it made a key for nothing')

    (folder / 'note').write_bytes(b'9 o\'clock')
    (folder / 'sub').mkdir()
    if status('lock', './note') != 0:
        sys.exit('it does not lock ./note')
    if status('open', 'note') != 1:
        sys.exit('it opened a box over a file that is there')
    (folder / 'note.locked').rename(folder / 'sub' / 'note.locked')
    if status('open', 'sub/note') != 0 or (folder / 'sub/note').read_bytes() != b'9 o\'clock':
        sys.exit('a box that has moved does not open')
    # Started in another folder it finds the same key, and makes no second one there.
    (folder / 'sub/note').unlink()
    if status('open', 'note', start=folder / 'sub') != 0 or len(list(top.rglob('backup.key'))) != 1:
        sys.exit('from another folder it does not find its key')
    if status('lock', str(key)) == 0:
        sys.exit('it locked its own key')

    # The same, on Linux: a file whose size is said to be 0 is locked
    # with all that is in it, and a full disk (here a limit) leaves no half of a file behind.
    if pathlib.Path('/proc/version').exists() and not sys.argv[1].endswith('.exe'):
        import resource

        def quiet(*arguments, **options):
            return subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, text=True,
                                  stdout=subprocess.PIPE, check=False, **options)

        key.unlink()
        version = folder / 'version'
        version.symlink_to('/proc/version')
        text = version.read_bytes()
        quiet('lock', 'version')
        version.unlink()
        if quiet('open', 'version').returncode != 0 or version.read_bytes() != text:
            sys.exit('it lost what is in /proc/version')

        # Longer than a secret may be.
        (folder / 'long').write_bytes(bytes(3_000_000))
        full = quiet('lock', 'long', restore_signals=False, preexec_fn=lambda: resource.setrlimit(
            resource.RLIMIT_FSIZE, (50_000, 50_000)))
        if full.returncode != 1 or 'full' not in full.stdout or any(folder.glob('long.*')):
            sys.exit('on a full disk: ' + full.stdout)
        if quiet('lock', 'long').returncode != 0:
            sys.exit('it does not lock a long file')

        # The key is its user's alone from its first moment, not only at the end.
        key.unlink()
        (folder / 'sub/note.locked').unlink()
        show_rights(sys.argv[1:] + ['lock', 'sub/note'], folder, key)
