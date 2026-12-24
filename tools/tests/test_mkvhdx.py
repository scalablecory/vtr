"""mkvhdx.py's disks and files, read back by what UEFI's chapter 5 and [MS-VHDX] say of them.

The reader here is written from those documents and shares nothing with the writer, not even
its constants. `hyperv_vhdx_qemu` has QEMU's opinion of a real image's file.
"""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import struct
import tempfile
import unittest
import uuid
import zlib

ROOT = Path(__file__).resolve().parents[2]
_SPEC = importlib.util.spec_from_file_location(
    'mkvhdx', ROOT / 'tools' / 'image-builder' / 'mkvhdx.py')
mkvhdx = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(mkvhdx)

KIB, MIB = 1024, 1024 * 1024


def fat(size=3 * MIB + 512, label=b'FAT12   ', label_at=54, sector=512):
    """Bytes with a FAT boot sector, and a pattern that shows where each sector went."""
    out = bytearray(b''.join(struct.pack('<Q', i) * 64 for i in range(size // 512)))
    out[0:90] = bytes(90)
    struct.pack_into('<H', out, 11, sector)
    out[label_at:label_at + len(label)] = label
    out[510:512] = b'\x55\xaa'
    return bytes(out)


def slow_crc32c(data):
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = crc >> 1 ^ (0x82F63B78 if crc & 1 else 0)
    return crc ^ 0xFFFFFFFF


def without_checksum(block, at):
    return block[:at] + bytes(4) + block[at + 4:]


class Partitions(unittest.TestCase):
    def setUp(self):
        self.esp = fat()
        self.disk = mkvhdx.gpt_disk(self.esp)
        self.last = len(self.disk) // 512 - 1

    def header(self, lba):
        raw = self.disk[lba * 512:lba * 512 + 92]
        names = ('signature', 'revision', 'size', 'crc', 'zero', 'own', 'other', 'first', 'last',
                 'guid', 'table', 'entries', 'entry_bytes', 'table_crc')
        out = dict(zip(names, struct.unpack('<8sIIIIQQQQ16sQIII', raw)))
        self.assertEqual(zlib.crc32(without_checksum(raw, 16)), out['crc'])
        table = self.disk[out['table'] * 512:][:out['entries'] * out['entry_bytes']]
        self.assertEqual(zlib.crc32(table), out['table_crc'])
        return out, table

    def test_the_disk_is_whole_mib_with_the_esp_in_it(self):
        self.assertEqual(len(self.disk), 6 * MIB)
        self.assertTrue(self.disk[MIB:MIB + len(self.esp)] == self.esp)

    def test_a_protective_mbr_covers_the_disk(self):
        self.assertEqual(self.disk[510:512], b'\x55\xaa')
        boot, kind = self.disk[446], self.disk[450]
        self.assertEqual((boot, kind), (0, 0xEE))
        self.assertEqual(struct.unpack_from('<II', self.disk, 454), (1, self.last))
        self.assertEqual(self.disk[462:510], bytes(48))

    def test_both_tables_are_sound_and_the_same(self):
        front, front_table = self.header(1)
        back, back_table = self.header(self.last)
        for each in (front, back):
            self.assertEqual((each['signature'], each['revision'], each['size'], each['zero']),
                             (b'EFI PART', 0x10000, 92, 0))
            self.assertEqual((each['entries'], each['entry_bytes']), (128, 128))
        self.assertEqual((front['own'], front['other']), (1, self.last))
        self.assertEqual((back['own'], back['other']), (self.last, 1))
        for name in ('first', 'last', 'guid'):
            self.assertEqual(front[name], back[name])
        self.assertTrue(front_table == back_table)
        # Neither table lies in what partitions may use, nor over the other structures.
        self.assertEqual((front['table'], front['first']), (2, 34))
        self.assertEqual((front['last'] + 1, back['table'] + 32), (back['table'], self.last))

    def test_the_one_partition_is_the_esp(self):
        head, table = self.header(1)
        kind, own, first, last, flags, name = struct.unpack_from('<16s16sQQQ72s', table)
        self.assertEqual(uuid.UUID(bytes_le=kind),
                         uuid.UUID('c12a7328-f81f-11d2-ba4b-00a0c93ec93b'))
        self.assertNotIn(own, (bytes(16), head['guid']))
        self.assertEqual((first, last), (2048, 2048 + len(self.esp) // 512 - 1))
        self.assertLessEqual(last, head['last'])
        self.assertEqual((flags, name.decode('utf-16-le').rstrip('\0')),
                         (0, 'EFI system partition'))
        self.assertEqual(table[128:], bytes(127 * 128))

    def test_an_esp_that_fills_its_last_mib_leaves_room_for_the_copy(self):
        self.assertEqual(len(mkvhdx.gpt_disk(fat(2 * MIB))), 4 * MIB)

    def test_first_bytes_lie_before_the_partition_record_and_change_nothing_else(self):
        for text in (b'switched', b'x' * 440):
            marked = mkvhdx.gpt_disk(self.esp, text)
            self.assertEqual(marked[:len(text)], text)
            self.assertTrue(marked[len(text):] == self.disk[len(text):])
        with self.assertRaises(ValueError):
            mkvhdx.gpt_disk(self.esp, b'x' * 441)

    def test_what_is_not_a_fat_file_system_is_refused(self):
        self.assertTrue(mkvhdx.gpt_disk(fat(MIB, b'FAT32   ', 82)))
        for bad in (b'', fat(MIB)[:-1], bytes(MIB), fat(MIB, b'NTFS    ', 3), self.disk,
                    fat(MIB, sector=4096)):
            with self.assertRaises(ValueError):
                mkvhdx.gpt_disk(bad)


class Vhdx(unittest.TestCase):
    def setUp(self):
        self.disk = mkvhdx.gpt_disk(fat())
        self.file = mkvhdx.fixed_vhdx(self.disk)

    def checked(self, at, size, signature):
        block = self.file[at:at + size]
        self.assertEqual(block[:4], signature)
        self.assertEqual(struct.unpack_from('<I', block, 4)[0],
                         slow_crc32c(without_checksum(block, 4)))
        return block

    def regions(self, at=192 * KIB):
        table = self.checked(at, 64 * KIB, b'regi')
        count, zero = struct.unpack_from('<II', table, 8)
        self.assertEqual(zero, 0)
        out = {}
        for i in range(count):
            guid, start, size, required = struct.unpack_from('<16sQII', table, 16 + 32 * i)
            out[str(uuid.UUID(bytes_le=guid))] = (start, size, required)
        self.assertEqual(table[16 + 32 * count:], bytes(64 * KIB - 16 - 32 * count))
        return out

    def metadata(self):
        start, size, _ = self.regions()['8b7ca206-4790-4b9a-b8fe-575f050f886e']
        region = self.file[start:start + size]
        signature, zero, count = struct.unpack_from('<8sHH', region)
        self.assertEqual((signature, zero, region[12:32]), (b'metadata', 0, bytes(20)))
        out, spans = {}, []
        for i in range(count):
            guid, at, length, flags, zero = struct.unpack_from('<16sIIII', region, 32 + 32 * i)
            self.assertEqual(zero, 0)
            self.assertGreaterEqual(at, 64 * KIB)
            self.assertLessEqual(at + length, size)
            spans.append((at, at + length))
            out[str(uuid.UUID(bytes_le=guid))] = (flags, region[at:at + length])
        spans.sort()
        self.assertTrue(all(a[1] <= b[0] for a, b in zip(spans, spans[1:])))
        return out

    def test_the_checksum_is_crc_32c(self):
        self.assertEqual(mkvhdx.crc32c(b'123456789'), 0xE3069283)

    def test_the_file_says_what_it_is(self):
        self.assertEqual(self.file[:8], b'vhdxfile')
        self.assertEqual(self.file[8:520].decode('utf-16-le').rstrip('\0'), 'vtr mkvhdx.py')

    def test_both_headers_are_valid_and_one_is_current(self):
        sequences = []
        for at in (64 * KIB, 128 * KIB):
            block = self.checked(at, 4 * KIB, b'head')
            (sequence, file_guid, data_guid, log_guid, log_version, version, log_bytes,
             log_at) = struct.unpack_from('<Q16s16s16sHHIQ', block, 8)
            sequences.append(sequence)
            self.assertNotEqual(file_guid, data_guid)
            self.assertNotIn(bytes(16), (file_guid, data_guid))
            self.assertEqual(log_guid, bytes(16))  # nothing to replay
            self.assertEqual((log_version, version), (0, 1))
            self.assertEqual((log_bytes, log_at), (MIB, MIB))
            self.assertEqual(block[80:], bytes(4 * KIB - 80))
        self.assertLess(sequences[0], sequences[1])

    def test_both_region_tables_are_the_same_and_name_the_two_required_regions(self):
        regions = self.regions()
        self.assertEqual(regions, self.regions(256 * KIB))
        self.assertEqual(sorted(regions), ['2dc27766-f623-4200-9d64-115e9bfd4a08',
                                           '8b7ca206-4790-4b9a-b8fe-575f050f886e'])
        for start, size, required in regions.values():
            self.assertEqual((start % MIB, size % MIB, required), (0, 0, 1))

    def test_nothing_in_the_file_overlaps(self):
        spans = [(0, MIB), (MIB, 2 * MIB)]  # the header section and the log
        spans += [(start, start + size) for start, size, _ in self.regions().values()]
        spans += [(at, at + MIB) for at in self.blocks()]
        spans.sort()
        self.assertTrue(all(a[1] == b[0] for a, b in zip(spans, spans[1:])))
        self.assertEqual(spans[-1][1], len(self.file))

    def test_the_metadata_describes_a_fixed_disk(self):
        items = self.metadata()
        values = {guid: value for guid, (_, value) in items.items()}
        flags = {guid: flag for guid, (flag, _) in items.items()}
        parameters = 'caa16737-fa36-4d43-b3b6-33f0aa44e76b'
        # Blocks of 1 MiB; all stay allocated; no parent.
        self.assertEqual(struct.unpack('<II', values[parameters]), (MIB, 1))
        self.assertEqual(struct.unpack('<Q', values['2fa54224-cd1b-4876-b211-5dbed83bf4b8'])[0],
                         len(self.disk))
        self.assertEqual(len(values['beca12ab-b2e6-4523-93ef-c309e000c746']), 16)
        self.assertEqual(struct.unpack('<I', values['8141bf1d-a96f-4709-ba47-f233a8faab5f'])[0],
                         512)
        self.assertEqual(struct.unpack('<I', values['cda348c7-445d-4471-9cc9-e9885251c556'])[0],
                         4096)
        self.assertEqual(flags.pop(parameters), 4)  # required, and the file's
        self.assertEqual(set(flags.values()), {6})  # required, and the virtual disk's
        self.assertEqual(len(items), 5)

    def blocks(self):
        start, _, _ = self.regions()['2dc27766-f623-4200-9d64-115e9bfd4a08']
        entries = struct.unpack_from('<%dQ' % (len(self.disk) // MIB), self.file, start)
        self.assertEqual({entry & 0xFFFFF for entry in entries}, {6})  # fully present
        return [(entry >> 20) * MIB for entry in entries]

    def test_the_blocks_hold_the_disk(self):
        self.assertTrue(b''.join(self.file[at:at + MIB] for at in self.blocks()) == self.disk)

    def test_a_sector_bitmap_entry_follows_each_whole_chunk_but_the_last(self):
        # A chunk is 4 GiB: 2^23 sectors of 512 bytes.
        def table(blocks):
            raw = mkvhdx._bat(blocks, 4)
            return struct.unpack('<%dQ' % (len(raw) // 8), raw)
        self.assertEqual(len(table(4096)), 4096)
        longer = table(4097)
        self.assertEqual(longer[4095:], ((4 + 4095) << 20 | 6, 0, (4 + 4096) << 20 | 6))

    def test_a_disk_of_part_of_a_mib_is_refused(self):
        for bad in (b'', bytes(MIB + 512)):
            with self.assertRaises(ValueError):
                mkvhdx.fixed_vhdx(bad)


class Files(unittest.TestCase):
    def run_main(self, directory, esp):
        paths = [os.path.join(directory, name) for name in ('esp.img', 'd.vhdx', 'd.raw')]
        Path(paths[0]).write_bytes(esp)
        mkvhdx.main([paths[0], paths[1], '--raw', paths[2]])
        return Path(paths[1]).read_bytes(), Path(paths[2]).read_bytes()

    def test_first_bytes_reach_the_file(self):
        with tempfile.TemporaryDirectory() as directory:
            esp, vhdx = Path(directory, 'esp.img'), Path(directory, 'd.vhdx')
            esp.write_bytes(fat(MIB))
            mkvhdx.main([str(esp), str(vhdx), '--first-bytes', 'switched'])
            written = vhdx.read_bytes()
        self.assertEqual(written[4 * MIB:4 * MIB + 9], b'switched\0')

    def test_one_esp_gives_one_file_and_another_gives_other_identities(self):
        with tempfile.TemporaryDirectory() as directory:
            first, raw = self.run_main(directory, fat(MIB))
            again, _ = self.run_main(directory, fat(MIB))
            changed = bytearray(fat(MIB))
            changed[-1] ^= 1
            other, _ = self.run_main(directory, bytes(changed))
        self.assertTrue(first == again)
        self.assertTrue(first[4 * MIB:] == raw)
        guid_at = 64 * KIB + 16
        self.assertNotEqual(first[guid_at:guid_at + 32], other[guid_at:guid_at + 32])

    def test_a_refusal_names_the_file_and_writes_nothing(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(SystemExit) as stopped, \
                    contextlib.redirect_stderr(io.StringIO()):
                self.run_main(directory, bytes(MIB))
            self.assertIn('esp.img: the ESP is not a FAT', str(stopped.exception))
            self.assertEqual(os.listdir(directory), ['esp.img'])


if __name__ == '__main__':
    unittest.main()
