"""Runs partition_door (the command given) on card images made here: a blank one, a photo card, and
the door's own after its table was damaged."""
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

BLOCK = 512
SIZE = 8 << 20


def door(*words, status=0):
    print('$ partition_door', *words, flush=True)
    p = subprocess.run([*sys.argv[1:], *words], capture_output=True, text=True, cwd=folder,
                       timeout=20)
    print(p.stdout, end='')
    if p.returncode != status or p.stderr:
        sys.exit(f'status {p.returncode}, and on stderr: {p.stderr}')


def damage(what, name, at, text):
    print(f'-- {what}')
    path = where / name
    image = bytearray(path.read_bytes())
    image[at:at + len(text)] = text
    path.write_bytes(image)


with tempfile.TemporaryDirectory() as folder:
    where = pathlib.Path(folder)
    print('-- a blank card')
    (where / 'card.img').write_bytes(bytes(SIZE))
    door('card.img')
    door('card.img')
    damage('a few bytes of the table are lost', 'card.img', BLOCK + 60, b'\0\0\0\0')
    door('card.img')
    door('card.img')
    damage('a program lies on the first copy of the table', 'card.img', 8192,
           b'a start program for a board')
    door('card.img', status=1)
    door('card.img', '--read')

    print('-- a card with photos')
    photos = bytearray(SIZE)
    photos[1 << 20:(1 << 20) + 7] = b'a photo'
    (where / 'photos.img').write_bytes(photos)
    door('photos.img', status=1)
    if (where / 'photos.img').read_bytes() != photos:
        sys.exit('the photos were written to')
    door('photos.img', '--erase')
    door('photos.img')
    door('nowhere.img', status=1)
    example_trouble.reports_lost_output([*sys.argv[1:], str(where / 'photos.img')])
