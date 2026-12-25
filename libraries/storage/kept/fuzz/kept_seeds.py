#!/usr/bin/env python3
"""Writes the hand-made seeds of kept_fuzz into corpus/ beside this file.

Each is the first byte that kept_fuzz.cpp describes, then the start of both areas, half and
half. The layout is the README's "On the medium", written here a second time.
"""
import struct
import zlib
from pathlib import Path

VALUE, OTHER = struct.pack("<III", 9, 8, 7), struct.pack("<III", 1, 2, 3)
IN_FLASH, PUT_RIGHT, VERSION_2, LOAD_OLDER = 1, 2, 4, 8
PAGE = 256  # a copy and each mark start one


def copy(rank, value, empty=False, version=1):
    rest = struct.pack("<IQII", len(value), rank, version, int(empty))
    rest += b"fuzz".ljust(32, b"\0") + value
    return b"vtrkept\2" + struct.pack("<I", zlib.crc32(b"\2" + rest)) + rest


def mark(of, rank):
    rest = struct.pack("<IQQ", struct.unpack_from("<I", of, 8)[0], rank, 0)
    return b"vtrmark\2" + struct.pack("<I", zlib.crc32(rest)) + rest


def on_blocks(*areas):
    """For each area its copy and what is where its mark is: the last 72 bytes of a half."""
    halves = [head.ljust(PAGE, b"\0") + behind.ljust(72, b"\0") for head, behind in areas]
    return b"".join(halves)


def flash_copy(rank, value, marks, **more):
    head = copy(rank, value, **more)
    return b"".join(piece.ljust(PAGE, b"\xff") for piece in (head, *(mark(head, m) for m in marks)))


def both(first, second, fill):
    size = max(len(first), len(second))
    return first.ljust(size, fill) + second.ljust(size, fill)


def seeds():
    older, newer = copy(3, VALUE), copy(6, OTHER)
    empty = copy(3, b"", True), copy(6, b"", True)
    yield "blocks_two_copies", 0, on_blocks((older, mark(older, 3)), (newer, mark(newer, 6)))
    yield "blocks_no_mark", 0, on_blocks((older, mark(older, 3)), (newer, mark(older, 3)))
    yield "blocks_claimed", 0, on_blocks((empty[0], mark(empty[0], 3)), (empty[1], b""))
    yield "blocks_neighbour", 0, on_blocks((older, mark(older, 3)), (b"", newer))
    first_format = b"vtrkept\1" + struct.pack("<I", zlib.crc32(b"\1" + older[12:])) + older[12:]
    yield "blocks_first_format", 0, both(first_format, b"", b"\0")
    yield "blocks_older_version", VERSION_2 | LOAD_OLDER, both(copy(3, VALUE[:4]), b"", b"\0")
    yield "blocks_last_rank", PUT_RIGHT, both(copy(1 << 62, VALUE), b"", b"\0")
    yield "flash_two_copies", IN_FLASH, both(
        flash_copy(3, VALUE, [3, 5, 7]), flash_copy(10, OTHER, [10]), b"\xff")
    yield "flash_no_mark", IN_FLASH, both(
        flash_copy(3, VALUE, [3]), flash_copy(6, OTHER, []) + b"\x55" * 32, b"\xff")
    yield "flash_put_right", IN_FLASH | PUT_RIGHT, both(
        flash_copy(3, VALUE, [3, 5]), flash_copy(6, OTHER, [6]), b"\xff")
    yield "flash_blank", IN_FLASH, b"\xff" * 8


def main():
    corpus = Path(__file__).resolve().parent / "corpus"
    corpus.mkdir(exist_ok=True)
    for name, how, body in seeds():
        (corpus / name).write_bytes(bytes([how]) + body)


if __name__ == "__main__":
    main()
