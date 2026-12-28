#!/usr/bin/env python3
"""Writes the UF2 file of an RP2350 image, which is copied onto the board's USB drive
(decision 0276). From the format's specification (github.com/microsoft/uf2) and the RP2350
datasheet, 5.5.2.

A UF2 file is a row of 512-byte blocks, each with 256 bytes for one address of the flash. The
bytes are those that the ELF file loads there: what lies in its LOAD segments, by physical
address (a variable's first value lies in the flash, not where the program reads it). Gaps
between them are written as zeros.

usage: elf2uf2.py input.elf output.uf2
"""
import contextlib
import os
import struct
import sys

PT_LOAD = 1
ET_EXEC = 2
EM_ARM = 40

# The flash of a Pico 2, 4 MB (its datasheet), in the chip's first window (RP2350 datasheet 2.2.3).
# The boot ROM would write what lies beyond it over the start again.
FLASH = range(0x10000000, 0x10400000)
PAGE = 256
MAGIC = 0x0A324655, 0x9E5D5157
MAGIC_END = 0x0AB16F30
FAMILY_ID_PRESENT = 0x2000
RP2350_ARM_S = 0xE48BFF59  # datasheet 5.5.3, Table 469: a Secure Arm program


class Error(Exception):
    """The file is no image for the RP2350; the text says why."""


def loaded(elf):
    """The (address, bytes) that a 32-bit Arm ELF file puts into the flash."""
    if len(elf) < 52 or elf[:4] != b'\x7fELF' or elf[4] != 1 or elf[5] != 1:
        raise Error('not a little-endian ELF32 file')
    if struct.unpack_from('<H', elf, 18)[0] != EM_ARM:
        raise Error('not for an Arm processor')
    if struct.unpack_from('<H', elf, 16)[0] != ET_EXEC:
        raise Error('not a linked program')
    table, = struct.unpack_from('<I', elf, 28)
    size, count = struct.unpack_from('<HH', elf, 42)
    if size < 32 or table + size * count > len(elf):
        raise Error('its program headers lie outside the file')
    parts = []
    for i in range(count):
        kind, offset, _, address, length = struct.unpack_from('<IIIII', elf, table + i * size)
        if kind != PT_LOAD or length == 0:
            continue
        if address not in FLASH or address + length > FLASH.stop:
            raise Error('it loads %d bytes at 0x%08x, which is not in the flash'
                        % (length, address))
        if offset + length > len(elf):
            raise Error('a segment lies outside the file')
        parts.append((address, elf[offset:offset + length]))
    if not parts:
        raise Error('it loads nothing into the flash')
    return sorted(parts)


def convert(elf):
    """The UF2 file for an ELF file, both as bytes."""
    parts = loaded(elf)
    first = parts[0][0] // PAGE * PAGE
    if first != FLASH.start:
        raise Error('nothing lies at 0x%08x, where the boot ROM starts to look' % FLASH.start)
    image = bytearray()
    for address, data in parts:
        at = address - first
        if at < len(image):
            raise Error('two segments share the address 0x%08x' % address)
        image += bytes(at - len(image)) + data
    image += bytes(-len(image) % PAGE)
    pages = len(image) // PAGE
    out = bytearray()
    for n in range(pages):
        out += struct.pack('<8I', *MAGIC, FAMILY_ID_PRESENT, first + n * PAGE, PAGE, n, pages,
                           RP2350_ARM_S)
        out += image[n * PAGE:(n + 1) * PAGE].ljust(476, b'\0')
        out += struct.pack('<I', MAGIC_END)
    return bytes(out)


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__.rstrip().rsplit('\n', 1)[1])
    with open(argv[1], 'rb') as f:
        elf = f.read()
    try:
        uf2 = convert(elf)
    except Error as e:
        # A file of an earlier build would be taken for this one's.
        with contextlib.suppress(FileNotFoundError):
            os.remove(argv[2])
        sys.exit('elf2uf2: %s: %s' % (argv[1], e))
    with open(argv[2], 'wb') as f:
        f.write(uf2)


if __name__ == '__main__':
    main(sys.argv)
