"""Runs partition_file (the command given) on images made here, byte by byte: a Raspberry Pi's
card, which has an MBR with a logical partition; a blank disk; a file that is no disk."""
import pathlib
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[4] / 'tools' / 'usage'))
import example_trouble  # noqa: E402

BLOCK = 512


def entry(kind, first, count):
    return struct.pack('<B3xB3xII', 0, kind, first, count)


def table(*entries):
    return bytes(446) + b''.join(entries).ljust(64, b'\0') + b'\x55\xaa'


def card():
    """Two primary partitions, and an extended one with one logical partition in it."""
    image = bytearray(8 << 20)
    image[:BLOCK] = table(entry(0x0c, 2048, 2048), entry(0x83, 4096, 6144),
                          entry(0x05, 10240, 6144))
    image[10240 * BLOCK:10241 * BLOCK] = table(entry(0x83, 2048, 4096))
    return image


def show(name, status=0):
    print(f'$ partition_file {name}', flush=True)
    p = subprocess.run([*sys.argv[1:], name], capture_output=True, text=True, cwd=folder,
                       timeout=20)
    print(p.stdout or p.stderr, end='')
    if p.returncode != status or bool(p.stderr) != bool(status):
        sys.exit(f'status {p.returncode}, and on stderr: {p.stderr}')


with tempfile.TemporaryDirectory() as folder:
    where = pathlib.Path(folder)
    (where / 'card.img').write_bytes(card())
    (where / 'blank.img').write_bytes(bytes(1 << 20))
    (where / 'letter.txt').write_bytes(b'Dear reader, ' * 100)
    show('card.img')
    show('blank.img')
    show('letter.txt')
    show('nowhere.img', status=1)
    example_trouble.reports_lost_output([*sys.argv[1:], str(where / 'card.img')])
