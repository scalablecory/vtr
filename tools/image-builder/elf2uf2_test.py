#!/usr/bin/env python3
"""Tests of elf2uf2.py: the blocks by the byte, what is loaded where, and the files refused.

usage: elf2uf2_test.py
       elf2uf2_test.py IMAGE.elf IMAGE.uf2    checks an image that was built, not the tool
"""
import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location('elf2uf2', os.path.join(HERE, 'elf2uf2.py'))
elf2uf2 = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(elf2uf2)

FLASH = 0x10000000
RAM = 0x20000000


def elf(segments, machine=40, bits=1, kind_of_file=2):
    """An ELF32 file of (kind, virtual address, physical address, bytes, size in memory)."""
    offset = 52 + 32 * len(segments)
    headers, body = b'', b''
    for kind, virtual, physical, data, memory in segments:
        headers += struct.pack('<8I', kind, offset + len(body), virtual, physical, len(data),
                               memory, 7, 4)
        body += data
    ident = b'\x7fELF' + bytes([bits, 1, 1]) + bytes(9)
    return (ident + struct.pack('<HHIIIIIHHHHHH', kind_of_file, machine, 1, FLASH, 52, 0, 0, 52, 32,
                                len(segments), 40, 0, 0) + headers + body)


def code(data, at=FLASH):
    return 1, at, at, data, len(data)


def blocks(uf2):
    """The file taken apart by the specification: (flags, address, n, of, family, data)."""
    assert len(uf2) % 512 == 0
    out = []
    for at in range(0, len(uf2), 512):
        m0, m1, flags, address, size, n, of, family = struct.unpack_from('<8I', uf2, at)
        end, = struct.unpack_from('<I', uf2, at + 508)
        assert (m0, m1, end) == (0x0A324655, 0x9E5D5157, 0x0AB16F30)
        assert not any(uf2[at + 32 + size:at + 508])
        out.append((flags, address, n, of, family, uf2[at + 32:at + 32 + size]))
    return out


class Blocks(unittest.TestCase):
    def test_a_page_of_the_flash_is_one_block(self):
        data = bytes(range(256))
        self.assertEqual(blocks(elf2uf2.convert(elf([code(data)]))),
                         [(0x2000, FLASH, 0, 1, 0xE48BFF59, data)])

    def test_each_block_has_its_number_its_address_and_their_count(self):
        data = bytes(n % 251 for n in range(700))
        got = blocks(elf2uf2.convert(elf([code(data)])))
        self.assertEqual([b[:4] for b in got],
                         [(0x2000, FLASH + 256 * n, n, 3) for n in range(3)])
        self.assertTrue(b''.join(b[5] for b in got) == data + bytes(68))

    def test_a_variable_goes_where_it_is_loaded_not_where_it_is_read(self):
        got = blocks(elf2uf2.convert(elf([code(b'c' * 256), (1, RAM, FLASH + 256, b'd' * 8, 64)])))
        self.assertEqual([(b[1], b[5]) for b in got],
                         [(FLASH, b'c' * 256), (FLASH + 256, b'd' * 8 + bytes(248))])

    def test_a_gap_is_written_as_zeros_and_the_order_in_the_file_does_not_matter(self):
        got = blocks(elf2uf2.convert(elf([code(b'b' * 4, FLASH + 600), code(b'a' * 4)])))
        image = b''.join(b[5] for b in got)
        self.assertTrue(image == b'a' * 4 + bytes(596) + b'b' * 4 + bytes(164))

    def test_what_has_no_bytes_in_the_file_is_left_out(self):
        got = blocks(elf2uf2.convert(elf([
            code(b'a' * 4), (1, RAM, RAM, b'', 4096), (0x70000001, 5, 5, b'zz', 2)])))
        self.assertEqual(len(got), 1)


class Refused(unittest.TestCase):
    def refused(self, data, text):
        with self.assertRaises(elf2uf2.Error) as caught:
            elf2uf2.convert(data)
        self.assertIn(text, str(caught.exception))

    def test_files_that_are_no_image(self):
        self.refused(b'', 'not a little-endian ELF32')
        self.refused(b'hello' * 20, 'not a little-endian ELF32')
        self.refused(elf([code(b'a')], bits=2), 'not a little-endian ELF32')
        self.refused(elf([code(b'a')], machine=243), 'not for an Arm')
        self.refused(elf([code(b'a')], kind_of_file=1), 'not a linked program')
        self.refused(elf([]), 'loads nothing')
        self.refused(elf([code(b'a' * 9)])[:-1], 'a segment lies outside')
        self.refused(elf([code(b'a')])[:60], 'program headers lie outside')

    def test_what_does_not_belong_into_the_flash(self):
        self.refused(elf([code(b'a' * 4), code(b'b', RAM)]), 'at 0x20000000')
        self.refused(elf([code(b'a' * 4), code(b'b' * 5, 0x103FFFFC)]), 'not in the flash')
        self.refused(elf([code(b'a' * 4), code(b'b', 0x10400000)]), 'not in the flash')
        last = elf2uf2.convert(elf([code(b'a' * 4), code(b'b' * 4, 0x103FFFFC)]))
        self.assertEqual(len(last), 2 * 4 * 1024 * 1024)

    def test_an_image_that_does_not_begin_where_the_boot_rom_looks(self):
        self.refused(elf([code(b'a', FLASH + 256)]), 'where the boot ROM starts')

    def test_two_segments_in_one_place(self):
        self.refused(elf([code(b'a' * 9), code(b'b', FLASH + 8)]), 'share the address')

    def test_the_program_says_so_and_leaves_no_file(self):
        with tempfile.TemporaryDirectory() as d:
            source, target = os.path.join(d, 'a.elf'), os.path.join(d, 'a.uf2')
            with open(source, 'wb') as f:
                f.write(b'nothing')
            for old in False, True:  # without and with the file of an earlier build
                if old:
                    with open(target, 'wb') as f:
                        f.write(b'an earlier one')
                run = subprocess.run([sys.executable, os.path.join(HERE, 'elf2uf2.py'), source,
                                      target], capture_output=True, text=True, check=False)
                self.assertEqual(run.returncode, 1)
                self.assertIn('not a little-endian ELF32', run.stderr)
                self.assertNotIn('Traceback', run.stderr)
                self.assertFalse(os.path.exists(target))


def check_image(elf_path, uf2_path):
    """What the boot ROM needs of a built image, read back from its UF2 file."""
    with open(uf2_path, 'rb') as f:
        got = blocks(f.read())
    image = b''.join(b[5] for b in got)
    with open(elf_path, 'rb') as f:
        elf_bytes = f.read()
    for address, data in elf2uf2.loaded(elf_bytes):
        assert image[address - FLASH:address - FLASH + len(data)] == data
    assert [b[1] for b in got] == [FLASH + 256 * n for n in range(len(got))]
    stack, reset = struct.unpack_from('<II', image)
    assert stack == RAM + 512 * 1024, hex(stack)
    assert reset & 1 and FLASH < reset < FLASH + len(image), hex(reset)
    # A debugger starts at the ELF's entry, the boot ROM through the table: the same code.
    assert struct.unpack_from('<I', elf_bytes, 24)[0] | 1 == reset, hex(reset)
    # The one IMAGE_DEF in the first 4 KB: a loop of itself (datasheet 5.9.5.1).
    block = struct.pack('<5I', 0xFFFFDED3, 0x10210142, 0x000001FF, 0, 0xAB123579)
    assert image[:4096].count(block) == 1 and image[:4096].count(block[:4]) == 1
    assert image.index(block) % 4 == 0
    print('%d blocks, %d bytes for the flash: ok' % (len(got), len(image)))


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1].endswith('.elf'):
        check_image(sys.argv[1], sys.argv[2])
    else:
        unittest.main()
