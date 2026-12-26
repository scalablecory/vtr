"""Runs block_file (the command given) on a disk image that is full of something else, on a place
that is too small and on a file that is not there; then says which blocks have changed."""
import pathlib
import subprocess
import sys
import tempfile

BLOCK = 512


def install(*args):
    print('$ block_file', *args, flush=True)
    p = subprocess.run([*sys.argv[1:], *args], capture_output=True, text=True, cwd=folder,
                       timeout=20)
    print(p.stdout, end='')


with tempfile.TemporaryDirectory() as folder:
    where = pathlib.Path(folder)
    old = b'\x5a' * (1 << 20)
    (where / 'disk.img').write_bytes(old)
    (where / 'system.img').write_bytes(b'\x42' * (4 * BLOCK))
    (where / 'odd.img').write_bytes(b'\x42' * (4 * BLOCK + 1))
    install('disk.img', '2045', 'system.img')
    install('disk.img', '100', 'odd.img')
    install('nowhere.img', '100', 'system.img')
    install('disk.img', '100', 'sytsem.img')
    print('changed by that:', (where / 'disk.img').read_bytes() != old)
    install('disk.img', '100', 'system.img')
    new = (where / 'disk.img').read_bytes()
    changed = [i // BLOCK for i in range(0, len(old), BLOCK) if new[i:i + BLOCK] != old[:BLOCK]]
    print('blocks of disk.img that changed:', *changed)
