"""Runs crypto_first (the command given) on a file, on the file with one letter changed, and
on one that is not there."""
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as folder:
    letter = pathlib.Path(folder, 'letter.txt')

    def run(*arguments):
        done = subprocess.run(sys.argv[1:] + list(arguments), cwd=folder, capture_output=True,
                              text=True)
        print('$ crypto_first', *arguments)
        print(done.stdout + done.stderr, end='')
        return done.stdout.split('\n')[0]

    letter.write_bytes(b'We meet at 8.\n')
    published = run('letter.txt')
    run('letter.txt', published.upper())
    letter.write_bytes(b'We meet at 9.\n')
    run('letter.txt', published)
    run('lettre.txt')
