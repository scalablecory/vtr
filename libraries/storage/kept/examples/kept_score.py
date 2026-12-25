"""Runs kept_score (the command given) on an image that is full of something else, on one that is
too small and on one that is not there; then says which blocks of the image have changed."""
import pathlib
import subprocess
import sys
import tempfile

BLOCK = 512


def play(*args):
    print('$ kept_score', *args, flush=True)
    p = subprocess.run([*sys.argv[1:], *args], capture_output=True, text=True, cwd=folder,
                       timeout=20)
    print(p.stdout, end='')


with tempfile.TemporaryDirectory() as folder:
    where = pathlib.Path(folder)
    old = b'\x5a' * (1 << 20)
    (where / 'game.img').write_bytes(old)
    (where / 'small.img').write_bytes(bytes(4096))
    play('game.img', '700')
    print('changed by that:', (where / 'game.img').read_bytes() != old)
    play('game.img', '--new')
    play('game.img', '700')
    play('game.img', '900')
    play('game.img', '300')
    play('game.img', '1200')
    play('small.img', '5')
    play('nowhere.img', '5')
    new = (where / 'game.img').read_bytes()
    changed = [i // BLOCK for i in range(0, len(old), BLOCK) if new[i:i + BLOCK] != old[:BLOCK]]
    print('blocks of game.img that changed:', *changed)
