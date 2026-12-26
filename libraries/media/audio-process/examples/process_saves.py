"""process_saves.py PROGRAM FILE: runs an example that writes the sound FILE, and then again where
a directory has that name: it has to say that the file cannot be written."""
import os
import subprocess
import sys
import tempfile

program, name = os.path.abspath(sys.argv[1]), sys.argv[2]
subprocess.run([program], check=True)
with tempfile.TemporaryDirectory() as folder:
    os.mkdir(os.path.join(folder, name))
    p = subprocess.run([program], cwd=folder, stdout=subprocess.PIPE, check=False)
    if p.returncode != 1 or not p.stdout.startswith(name.encode() + b': '):
        sys.exit('not saved, and it said: status %d, %r' % (p.returncode, p.stdout))
