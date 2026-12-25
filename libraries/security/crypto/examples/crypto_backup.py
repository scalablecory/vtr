"""Runs crypto_backup (the command given): a letter is locked, lost and brought back, and then
its box, its name and the key are changed."""
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    letter, key = folder / 'letter.txt', folder / 'backup.key'

    def run(*arguments):
        done = subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, capture_output=True,
                              text=True)
        print('$ crypto_backup', *arguments)
        print(done.stdout + done.stderr, end='')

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
