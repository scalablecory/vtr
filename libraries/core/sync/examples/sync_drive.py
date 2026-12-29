"""Gives sync_drive (the command given) a file, then one that does not open until somebody
writes to it, as a drive that is gone does not answer: a named pipe."""
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import time

with tempfile.TemporaryDirectory() as folder:
    letter, gone = pathlib.Path(folder, 'letter.txt'), pathlib.Path(folder, 'gone.txt')
    letter.write_text('Dear Ada,\nit rains.\n', encoding='utf-8')
    print('$ sync_drive letter.txt', flush=True)
    status = subprocess.run([*sys.argv[1:], str(letter)]).returncode
    os.mkfifo(gone)
    print('$ sync_drive gone.txt', flush=True)
    with subprocess.Popen([*sys.argv[1:], str(gone)], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True) as reader:
        told = reader.stderr.readline()  # three seconds after the end began
        time.sleep(0.2)
        if reader.poll() is not None:
            sys.exit('it ended while the read was under way')
        gone.write_text('Dear Ada,\nit rains.\n', encoding='utf-8')  # the drive is back
        print(reader.stdout.read(), end='')
        told = re.sub(r'\(.*[/\\]', '(', told)
        print(re.sub(r'3\.\d seconds', '3.0 seconds', told), end='')
        status = status or reader.wait()
sys.exit(status)
