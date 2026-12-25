"""Writes the seeds of drive_fuzz into a directory: small FAT12 disks of 256 blocks, each
with what a drive meets: its file, the file that a cut keep() left beside it, whole or not,
a volume that needs a repair, and a partition.

usage: drive_seeds.py DIRECTORY
"""

import struct
import sys
import zlib
from pathlib import Path

BLOCK = 512
BLOCKS = 256
ROOT_ENTRIES = 32
DATA = 1 + 2 + ROOT_ENTRIES * 32 // BLOCK  # the boot sector, two FATs, the first directory


def short_entry(name, cluster, size):
    """A directory entry; `name` has eleven bytes."""
    return name + struct.pack("<BBBHHHHHHHI", 0x20, 0, 0, 0, 0x5C98, 0x5C98, 0, 0, 0x5C98,
                              cluster, size)


def long_entries(name, short):
    """The entries of a long name, the last part first, as they stand on the disk."""
    checksum = 0
    for byte in short:
        checksum = ((checksum >> 1) + ((checksum & 1) << 7) + byte) & 0xFF
    units = list(name.encode("utf-16-le"))
    units = [units[i] | units[i + 1] << 8 for i in range(0, len(units), 2)]
    if len(units) % 13:
        units.append(0)
    units += [0xFFFF] * (-len(units) % 13)
    count = len(units) // 13
    out = b""
    for part in range(count, 0, -1):
        piece = units[(part - 1) * 13:part * 13]
        order = part | (0x40 if part == count else 0)
        out += struct.pack("<B5HBBB6HH2H", order, *piece[:5], 0x0F, 0, checksum, *piece[5:11],
                           0, *piece[11:])
    return out


def volume(files, marked=False, hidden=0):
    """A FAT12 volume; `files` are (long name or None, short name, bytes)."""
    boot = bytearray(BLOCK)
    boot[0:3] = b"\xeb\x3c\x90"
    boot[3:11] = b"VTRSEED "
    struct.pack_into("<HBHBHHBHHHII", boot, 11, BLOCK, 1, 1, 2, ROOT_ENTRIES, BLOCKS - hidden,
                     0xF8, 1, 63, 255, hidden, 0)
    boot[37] = 1 if marked else 0
    boot[38] = 0x29
    boot[43:62] = b"NO NAME    FAT12   "
    boot[510:] = b"\x55\xaa"
    clusters = [0xFF8, 0xFFF]
    directory, data = b"", b""
    for long_name, short, content in files:
        first = len(clusters) if content else 0
        count = -(-len(content) // BLOCK)
        clusters += [first + i + 1 for i in range(count - 1)] + [0xFFF] * (count > 0)
        if long_name:
            directory += long_entries(long_name, short)
        directory += short_entry(short, first, len(content))
        data += content.ljust(count * BLOCK, b"\0")
    fat = bytearray(BLOCK)
    for number, value in enumerate(clusters):
        at = number * 3 // 2
        pair = fat[at] | fat[at + 1] << 8
        pair |= value << 4 if number % 2 else value
        fat[at:at + 2] = struct.pack("<H", pair)
    return bytes(boot) + bytes(fat) * 2 + directory.ljust(ROOT_ENTRIES * 32, b"\0") + data


def beside(content, checksum=None):
    """The file that a keep() of `content` puts beside OURS.TXT."""
    checksum = zlib.crc32(content) if checksum is None else checksum
    return (f"OURS.TXT.{checksum:08X}.new", b"OURSTX~1NEW", content)


def seeds():
    """The name and the bytes of each."""
    old = (None, b"OURS    TXT", b"old settings\n")
    new = b"new settings, a little longer\n" * 20
    partition = bytearray(BLOCK * 8)
    struct.pack_into("<BBBBBBBBII", partition, 446, 0, 0, 2, 0, 0x01, 0, 0, 0, 8, BLOCKS - 8)
    partition[510:512] = b"\x55\xaa"
    yield "empty_volume", volume([])
    yield "file", volume([old])
    yield "file_marked", volume([old], marked=True)
    yield "both", volume([old, beside(new)], marked=True)
    yield "beside", volume([beside(new)], marked=True)
    yield "beside_broken", volume([beside(new, 0x12345678)], marked=True)
    yield "beside_empty_file", volume([(None, old[1], b""), beside(new)], marked=True)
    yield "beside_two", volume([beside(new, 1), beside(new)], marked=True)
    yield "marked_not_ours", volume([(None, b"OTHER   TXT", b"x")], marked=True)
    yield "partition", bytes(partition) + volume([old], hidden=8)
    yield "nothing", b"\0" * BLOCK


def main():
    where = Path(sys.argv[1])
    where.mkdir(parents=True, exist_ok=True)
    for name, disk in seeds():
        (where / name).write_bytes(b"\0" + disk)


if __name__ == "__main__":
    main()
