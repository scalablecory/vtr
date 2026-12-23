#!/usr/bin/env python3
"""Writes rp1_gpio_fuzz's seed corpus (fuzz/rp1_gpio_corpus/).

Usage: rp1_gpio_seeds.py [OUT_DIR]

A seed is byte 0 (pins: a = b0 % 28 an input armed for rising edges with a level wait for
high, b = b0 / 28 % 28 an output armed for both), then one little-endian dword per BAR read,
in the order rp1_gpio_fuzz.cpp makes them: CHIP_ID, pad a, pad b, RIO_IN, then per poll
PCIE_INTS and a STATUS for each flagged pin, lowest first (a second one at once when the
first showed an edge but not every kind the pin is armed for).
"""
import os
import struct
import sys

CHIP_ID_C0 = 0x20001927
PAD_RESET = 0x52  # input on, 4 mA, Schmitt (Table 21 with IE set)
EDGE_LOW, EDGE_HIGH, LEVEL_HIGH = 1 << 20, 1 << 21, 1 << 23

PIN_A, PIN_B = 4, 0
PICK = PIN_A + 28 * PIN_B


def seed(*dwords):
    return bytes([PICK]) + b''.join(struct.pack('<I', d & 0xffffffff) for d in dwords)


PREFIX = (CHIP_ID_C0, PAD_RESET, PAD_RESET, 0)
SEEDS = {
    'seed-quiet': seed(*PREFIX, 0, 0, 0),
    'seed-edges': seed(*PREFIX, (1 << PIN_B) | (1 << PIN_A), EDGE_LOW | EDGE_HIGH,
                       EDGE_LOW | EDGE_HIGH),
    'seed-falling-on-rising-pin': seed(*PREFIX, 1 << PIN_A, EDGE_LOW),
    'seed-edge-taken-by-reset': seed(*PREFIX, 1 << PIN_B, EDGE_HIGH | LEVEL_HIGH, 0,
                                     1 << PIN_B, EDGE_LOW, 0xffffffff),
    'seed-level-high': seed(*PREFIX, 1 << PIN_A, LEVEL_HIGH),
    'seed-ints-all-ones': seed(*PREFIX, 0xffffffff, 1 << PIN_A, EDGE_HIGH),
    'seed-ints-reserved': seed(*PREFIX, 0x10000000 | (1 << PIN_A)),
    'seed-status-all-ones': seed(*PREFIX, 1 << PIN_A, 0xffffffff),
    'seed-pad-gone': seed(CHIP_ID_C0, 0xffffffff, 0xffffffff),
    'seed-every-pin': seed(*PREFIX, 0x0fffffff, *([EDGE_HIGH | LEVEL_HIGH] * 28)),
}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), 'rp1_gpio_corpus')
    os.makedirs(out, exist_ok=True)
    for name, data in SEEDS.items():
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)
    print(f'{len(SEEDS)} seeds in {out}')


if __name__ == '__main__':
    main()
