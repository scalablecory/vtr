#!/usr/bin/env python3
"""Make a disk a Generation 2 Hyper-V VM boots from an EFI system partition (decision 0204).

The input is a FAT file system as mkesp.sh writes it. It becomes the one partition of a
disk with a GUID partition table (UEFI specification, chapter 5: a protective MBR, the
table at the start and its copy at the end), and the disk becomes a fixed VHDX, whose
structures are those of [MS-VHDX] 8.0 (the section is named beside each).

The same input gives the same file: every GUID is taken from a hash of the contents. Two
disks made from one image therefore have the same identity, as two copies of a file do;
give a VM only one of them.

usage: mkvhdx.py esp.img disk.vhdx [--raw disk.raw] [--first-bytes TEXT]
--raw also writes the disk as it is inside the VHDX, for `qemu-img compare`.
--first-bytes puts TEXT at the start of the disk, for a program that writes only to a disk
with its own mark there. Those are the bytes where a BIOS finds its boot code: UEFI firmware
does not use them (UEFI 5.2.3, table 5-3), and no partition covers them.
"""
import argparse
import hashlib
import struct
import sys
import uuid
import zlib

MIB = 1 << 20
SECTOR = 512

# The disk: the partition starts at 1 MiB, and the last MiB holds the table's copy.
GPT_ENTRIES, GPT_ENTRY_BYTES = 128, 128
GPT_TABLE_SECTORS = GPT_ENTRIES * GPT_ENTRY_BYTES // SECTOR
FIRST_USABLE = 2 + GPT_TABLE_SECTORS
BOOT_CODE_BYTES = 440  # of the MBR; the disk's signature follows
ESP_TYPE = uuid.UUID('C12A7328-F81F-11D2-BA4B-00A0C93EC93B')

# The file: the header section, then the log, the metadata, the BAT and the blocks.
LOG_AT, METADATA_AT, BAT_AT = 1 * MIB, 2 * MIB, 3 * MIB
LOG_BYTES = METADATA_BYTES = MIB
BLOCK_BYTES = MIB  # the smallest there is, so that no block is only partly used
PHYSICAL_SECTOR = 4096
CHUNK_RATIO = (1 << 23) * SECTOR // BLOCK_BYTES  # payload blocks to a sector bitmap block
DISK_BYTES_MAX = 1 << 36  # 64 GiB, far more than an image; the BAT then fits in 1 MiB
BLOCK_FULLY_PRESENT = 6

BAT_REGION = uuid.UUID('2DC27766-F623-4200-9D64-115E9BFD4A08')
METADATA_REGION = uuid.UUID('8B7CA206-4790-4B9A-B8FE-575F050F886E')
FILE_PARAMETERS = uuid.UUID('CAA16737-FA36-4D43-B3B6-33F0AA44E76B')
VIRTUAL_DISK_SIZE = uuid.UUID('2FA54224-CD1B-4876-B211-5DBED83BF4B8')
VIRTUAL_DISK_ID = uuid.UUID('BECA12AB-B2E6-4523-93EF-C309E000C746')
LOGICAL_SECTOR_SIZE = uuid.UUID('8141BF1D-A96F-4709-BA47-F233A8FAAB5F')
PHYSICAL_SECTOR_SIZE = uuid.UUID('CDA348C7-445D-4471-9CC9-E9885251C556')
LEAVE_BLOCKS_ALLOCATED = 1
IS_VIRTUAL_DISK, IS_REQUIRED = 2, 4


def _crc32c_table():
    table = []
    for value in range(256):
        for _ in range(8):
            value = value >> 1 ^ (0x82F63B78 if value & 1 else 0)
        table.append(value)
    return table


_CRC32C = _crc32c_table()


def crc32c(data):
    crc = 0xFFFFFFFF
    for byte in data:
        crc = crc >> 8 ^ _CRC32C[(crc ^ byte) & 0xFF]
    return crc ^ 0xFFFFFFFF


def guid_of(role, data_hash):
    """A GUID for one use, from the contents: version 8 of RFC 9562, the free-form one."""
    raw = bytearray(hashlib.sha256(role.encode() + data_hash).digest()[:16])
    raw[6] = raw[6] & 0x0F | 0x80
    raw[8] = raw[8] & 0x3F | 0x80
    return uuid.UUID(bytes=bytes(raw))


def check_esp(esp):
    """Refuses what is not a bare FAT file system of whole sectors, by its boot sector."""
    if len(esp) == 0 or len(esp) % SECTOR:
        raise ValueError('the ESP is not a whole number of %d-byte sectors' % SECTOR)
    if esp[510:512] != b'\x55\xaa' or not (esp[54:57] == b'FAT' or esp[82:87] == b'FAT32'):
        raise ValueError('the ESP is not a FAT file system (mkesp.sh writes one)')
    if struct.unpack_from('<H', esp, 11)[0] != SECTOR:
        raise ValueError('the FAT file system does not have %d-byte sectors' % SECTOR)
    if len(esp) > DISK_BYTES_MAX - 3 * MIB:
        raise ValueError('the ESP is over the size this tool is for')


def _gpt_header(own, other, table, disk_guid, last_usable, table_crc):
    fields = struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x00010000, 92, 0, 0, own, other,
                         FIRST_USABLE, last_usable, disk_guid.bytes_le, table, GPT_ENTRIES,
                         GPT_ENTRY_BYTES, table_crc)
    return fields[:16] + struct.pack('<I', zlib.crc32(fields)) + fields[20:]


def gpt_disk(esp, first_bytes=b''):
    """The disk, whole MiB, with `esp` as its one partition and `first_bytes` at its start."""
    check_esp(esp)
    if len(first_bytes) > BOOT_CODE_BYTES:
        raise ValueError('more than %d first bytes: the partition table would lose some'
                         % BOOT_CODE_BYTES)
    first = MIB // SECTOR
    last = first + len(esp) // SECTOR - 1
    size = (MIB + len(esp) + MIB + MIB - 1) // MIB * MIB
    end = size // SECTOR - 1
    digest = hashlib.sha256(esp).digest()

    table = bytearray(GPT_ENTRIES * GPT_ENTRY_BYTES)
    struct.pack_into('<16s16sQQQ72s', table, 0, ESP_TYPE.bytes_le,
                     guid_of('partition', digest).bytes_le, first, last, 0,
                     'EFI system partition'.encode('utf-16-le'))
    table_crc = zlib.crc32(table)
    disk_guid = guid_of('disk', digest)
    last_usable = end - GPT_TABLE_SECTORS - 1

    disk = bytearray(size)
    disk[:len(first_bytes)] = first_bytes
    # The protective MBR: one partition of type 0xEE over all but itself.
    struct.pack_into('<B3sB3sII', disk, 446, 0, b'\x00\x02\x00', 0xEE, b'\xff\xff\xff', 1, end)
    disk[510:512] = b'\x55\xaa'
    disk[SECTOR:SECTOR + 92] = _gpt_header(1, end, 2, disk_guid, last_usable, table_crc)
    disk[2 * SECTOR:2 * SECTOR + len(table)] = table
    disk[MIB:MIB + len(esp)] = esp
    copy = (last_usable + 1) * SECTOR
    disk[copy:copy + len(table)] = table
    disk[end * SECTOR:end * SECTOR + 92] = _gpt_header(end, 1, last_usable + 1, disk_guid,
                                                       last_usable, table_crc)
    return bytes(disk)


def _with_checksum(block):
    """`block` with its CRC-32C at byte 4, computed with those bytes zero."""
    return block[:4] + struct.pack('<I', crc32c(block)) + block[8:]


def _header(sequence, file_guid, data_guid):
    """2.2.2: no log to replay, which the zero LogGuid says."""
    fields = struct.pack('<4sIQ16s16s16sHHIQ', b'head', 0, sequence, file_guid.bytes_le,
                         data_guid.bytes_le, bytes(16), 0, 1, LOG_BYTES, LOG_AT)
    return _with_checksum(fields.ljust(4096, b'\0'))


def _region_table(bat_bytes):
    """2.2.3."""
    table = struct.pack('<4sIII', b'regi', 0, 2, 0)
    for guid, at, size in ((BAT_REGION, BAT_AT, bat_bytes),
                           (METADATA_REGION, METADATA_AT, METADATA_BYTES)):
        table += struct.pack('<16sQII', guid.bytes_le, at, size, 1)
    return _with_checksum(table.ljust(64 * 1024, b'\0'))


def _metadata(disk_bytes, disk_id):
    """2.6: the table, and the items from 64 KiB on."""
    items = (
        (FILE_PARAMETERS, IS_REQUIRED, struct.pack('<II', BLOCK_BYTES, LEAVE_BLOCKS_ALLOCATED)),
        (VIRTUAL_DISK_SIZE, IS_VIRTUAL_DISK | IS_REQUIRED, struct.pack('<Q', disk_bytes)),
        (VIRTUAL_DISK_ID, IS_VIRTUAL_DISK | IS_REQUIRED, disk_id.bytes_le),
        (LOGICAL_SECTOR_SIZE, IS_VIRTUAL_DISK | IS_REQUIRED, struct.pack('<I', SECTOR)),
        (PHYSICAL_SECTOR_SIZE, IS_VIRTUAL_DISK | IS_REQUIRED, struct.pack('<I', PHYSICAL_SECTOR)),
    )
    table = struct.pack('<8sHH20s', b'metadata', 0, len(items), b'')
    values = b''
    for guid, flags, value in items:
        table += struct.pack('<16sIIII', guid.bytes_le, 64 * 1024 + len(values), len(value),
                             flags, 0)
        values += value
    return table.ljust(64 * 1024, b'\0') + values


def _bat(blocks, first_block_mib):
    """2.5: each payload block present, in order; the sector bitmaps' entries stay zero."""
    entries = []
    for block in range(blocks):
        if block and block % CHUNK_RATIO == 0:
            entries.append(0)
        entries.append((first_block_mib + block) << 20 | BLOCK_FULLY_PRESENT)
    return struct.pack('<%dQ' % len(entries), *entries)


def fixed_vhdx(disk):
    """The bytes of a fixed VHDX file that holds `disk`, a whole number of MiB."""
    if len(disk) == 0 or len(disk) % BLOCK_BYTES or len(disk) > DISK_BYTES_MAX:
        raise ValueError('the disk is not a whole number of MiB, or is too large')
    digest = hashlib.sha256(disk).digest()
    blocks_at = BAT_AT + MIB
    bat = _bat(len(disk) // BLOCK_BYTES, blocks_at // MIB)
    out = bytearray(blocks_at)

    def put(at, data):
        out[at:at + len(data)] = data

    put(0, b'vhdxfile' + 'vtr mkvhdx.py'.encode('utf-16-le'))  # 2.2.1
    file_guid, data_guid = guid_of('file write', digest), guid_of('data write', digest)
    put(64 * 1024, _header(1, file_guid, data_guid))
    put(128 * 1024, _header(2, file_guid, data_guid))
    for at in (192 * 1024, 256 * 1024):
        put(at, _region_table(MIB))
    put(METADATA_AT, _metadata(len(disk), guid_of('virtual disk', digest)))
    put(BAT_AT, bat)
    return bytes(out) + disk


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('esp')
    ap.add_argument('vhdx')
    ap.add_argument('--raw', help='also write the disk alone')
    ap.add_argument('--first-bytes', metavar='TEXT', default='',
                    help="put TEXT at the disk's start, where UEFI leaves %d bytes unused"
                    % BOOT_CODE_BYTES)
    args = ap.parse_args(argv)
    with open(args.esp, 'rb') as f:
        esp = f.read()
    try:
        disk = gpt_disk(esp, args.first_bytes.encode())
    except ValueError as e:
        sys.exit('mkvhdx: %s: %s' % (args.esp, e))
    with open(args.vhdx, 'wb') as f:
        f.write(fixed_vhdx(disk))
    if args.raw:
        with open(args.raw, 'wb') as f:
            f.write(disk)


if __name__ == '__main__':
    main()
