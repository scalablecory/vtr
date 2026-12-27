"""Runs fat_card (the command given) on card.img, which fat_first wrote beside it, then on the
same card with a partition table before it, and on files that are no card."""
import pathlib
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

BLOCK = 512
FIRST = 2048  # where the partition starts


def partitioned(volume):
    """A disk with an MBR and one partition, which holds the volume."""
    entry = struct.pack('<B3xB3xII', 0, 0x0C, FIRST, len(volume) // BLOCK)
    mbr = bytes(446) + entry + bytes(48) + b'\x55\xaa'
    return mbr + bytes((FIRST - 1) * BLOCK) + volume


def show(name, *path, status=0):
    print(f'$ fat_card {name}', *path, flush=True)
    p = subprocess.run([*sys.argv[1:], name, *path], capture_output=True, text=True, cwd=folder,
                       timeout=20)
    lines = (p.stdout or p.stderr).splitlines()
    print(*lines[:4], sep='\n')
    if len(lines) > 4:
        print('(and so on)')
    if p.returncode != status or bool(p.stderr) != bool(status):
        sys.exit(f'status {p.returncode}, and on stderr: {p.stderr}')


card = pathlib.Path('card.img').read_bytes()
with tempfile.TemporaryDirectory() as folder:
    where = pathlib.Path(folder)
    (where / 'card.img').write_bytes(card)
    (where / 'disk.img').write_bytes(partitioned(card))
    (where / 'holiday.jpg').write_bytes(b'\xff\xd8\xff\xe0' * 4096)
    show('card.img')
    show('card.img', '/2026')
    show('disk.img', '/2026/december, kitchen window.csv')
    show('disk.img', '/2027', status=1)
    show('holiday.jpg', status=1)
    show('nowhere.img', status=1)
    example_trouble.reports_lost_output([*sys.argv[1:], str(where / 'card.img')])
