#!/usr/bin/env python3
"""Writes rp1_adc_fuzz's seed corpus (fuzz/rp1_adc_corpus/).

Usage: rp1_adc_seeds.py [OUT_DIR]

A seed is byte 0 (the input, b0 % 5, and the capture's samples, 1 + (b0 >> 3) % 16), then
one little-endian dword per BAR read, in the order rp1_adc_fuzz.cpp makes them: CHIP_ID,
CS and FCS at start (then FCS's LEVEL entries), then per operation an FCS for its drain
(and its entries), and per poll an FCS and the entries its LEVEL says (adc.hpp's layout:
LEVEL at 19:16, OVER at 11, an entry's ERR at 15).
"""
import os
import struct
import sys

CHIP_ID_C0 = 0x20001927
LEVEL = 16
OVER = 1 << 11
ERR = 1 << 15

PICK = 2 | (3 << 3)  # input 2, four samples


def seed(*dwords):
    return bytes([PICK]) + b''.join(struct.pack('<I', d & 0xffffffff) for d in dwords)


START = (CHIP_ID_C0, 0, 0)  # CHIP_ID, CS, FCS empty
SEEDS = {
    'seed-quiet': seed(*START),
    # The capture's drain, then two polls of two entries, then the read's drain and entry.
    'seed-capture': seed(*START, 0, 2 << LEVEL, 0x800, 0x801, 2 << LEVEL, 0x802, 0x803,
                         0, 1 << LEVEL, 0x123),
    'seed-overflow': seed(*START, 0, (4 << LEVEL) | OVER, 1, 2, 3, 4, 0, 1 << LEVEL, 5),
    'seed-error': seed(*START, 0, 1 << LEVEL, ERR | 7, 0, 1 << LEVEL, 9),
    'seed-gone': seed(*START, 0, 0xffffffff, 0xffffffff),
    'seed-deep-level': seed(*START, 0, 15 << LEVEL, 1, 2, 3, 4, 5, 6),
}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), 'rp1_adc_corpus')
    os.makedirs(out, exist_ok=True)
    for name, data in SEEDS.items():
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)


if __name__ == '__main__':
    main()
