#!/usr/bin/env python3
"""Writes tests/qr_vectors.hpp: symbols made by an independent encoder, python-qrcode
(the distribution's python3-qrcode 7.4.2), for qr_vectors_test to compare its own with.
Run by hand, not by a test: python3 libraries/formats/qr/tests/make_vectors.py > FILE.

For each version 1 to 40 and level L, M, Q, H, two texts in one byte-mode segment: one of
the version's whole byte capacity and one about half of it (with min_version set, so the
version is the same), each a run of the bytes `text_bytes` makes from (version, level,
length). Each vector names the mask python-qrcode chose by its penalty rules and the
FNV-1a 64 of the modules, row by row from the top left, a byte 0 or 1 each
(qr_vectors_test.cpp's digest). Then, for each mask 0 to 7, version 5-Q made with that
mask given.
"""
import sys

import qrcode
import qrcode.util

LEVELS = [qrcode.constants.ERROR_CORRECT_L, qrcode.constants.ERROR_CORRECT_M,
          qrcode.constants.ERROR_CORRECT_Q, qrcode.constants.ERROR_CORRECT_H]
LEVEL_NAMES = ['low', 'medium', 'quartile', 'high']


def text_bytes(version, level, length):
    """The text of a vector: an LCG's bytes (qr_vectors_test.cpp's text_of)."""
    x = version * 4 + level + length * 977
    out = bytearray()
    for _ in range(length):
        x = (x * 1103515245 + 12345) % (1 << 31)
        out.append((x >> 16) & 0xFF)
    return bytes(out)


def capacity(version, level):
    """The bytes one byte-mode segment holds: python-qrcode's data codewords less 4 and
    the count's bits."""
    blocks = qrcode.base.rs_blocks(version, LEVELS[level])
    data = sum(b.data_count for b in blocks)
    return (data * 8 - 4 - (8 if version <= 9 else 16)) // 8


def symbol(text, version, level, mask=None):
    """(mask, modules) of python-qrcode's symbol."""
    q = qrcode.QRCode(version=version, error_correction=LEVELS[level], border=0,
                      mask_pattern=mask)
    q.add_data(qrcode.util.QRData(text, mode=qrcode.util.MODE_8BIT_BYTE))
    q.make(fit=False)
    modules = [list(row) for row in q.modules]
    # best_mask_pattern() redraws q.modules for each mask it tries: the symbol is taken
    # first.
    chosen = mask if mask is not None else q.best_mask_pattern()
    return chosen, modules


def digest(modules):
    """FNV-1a 64 over the modules, a byte 0 or 1 each, row by row."""
    h = 0xcbf29ce484222325
    for row in modules:
        for m in row:
            h ^= 1 if m else 0
            h = (h * 0x100000001b3) % (1 << 64)
    return h


def main():
    out = sys.stdout
    out.write('// Symbols of python-qrcode 7.4.2 for qr_vectors_test.cpp, written by '
              'make_vectors.py\n'
              '// (its docstring says what each is): do not edit.\n')
    out.write('#pragma once\n\n#include <cstddef>\n#include <cstdint>\n'
              '#include <vtr/qr/qr.hpp>\n\n')
    out.write('// One symbol: its version and level, its text\'s length (the text is '
              'text_of\'s), the\n'
              '// mask python-qrcode chose or was given, and the digest of its modules.\n')
    out.write('struct qr_vector {\n  int version;\n  vtr::qr::ecc level;\n  std::size_t length;\n'
              '  int mask;\n  bool mask_given;\n  std::uint64_t digest;\n};\n\n')
    out.write('inline constexpr qr_vector qr_vectors[] = {\n')
    for version in range(1, 41):
        for level in range(4):
            full = capacity(version, level)
            for length in (full, full // 2):
                mask, modules = symbol(text_bytes(version, level, length), version, level)
                out.write('    {%d, vtr::qr::ecc::%s, %d, %d, false, 0x%016xull},\n' % (
                    version, LEVEL_NAMES[level], length, mask, digest(modules)))
    for mask in range(8):
        length = capacity(5, 2)
        _, modules = symbol(text_bytes(5, 2, length), 5, 2, mask)
        out.write('    {5, vtr::qr::ecc::quartile, %d, %d, true, 0x%016xull},\n' % (
            length, mask, digest(modules)))
    out.write('};\n')


if __name__ == '__main__':
    main()
