#!/usr/bin/env python3
"""Append a kernel image's embedded name table (decision 0107 item 10) to its raw Image.

An arm64 kernel image (platforms/aarch64-kernel, decision 0050) is the ELF made into a flat
file by `llvm-objcopy -O binary`, which keeps no section past the loaded bytes. An image that
refers to `__trace_names` (uefi-common's frame_names.cpp, which vtr_kernel_image links unless
NO_TRACE_NAMES) gets the table trace_names.py writes, at that symbol: kernel.ld PROVIDEs it at
`__image_end`, the page after the bss. The file is padded with zeros up to there (bytes the
bss would hold, which the entry clears), the table follows, and the Image header's image size
(its third field, the u64 at offset 16) becomes the table's end rounded up to a page, so the
loader puts nothing over the table and the platform (entry.cpp's `loaded_size`) gives no page
of it to the memory provider. An image without the symbol is left as it is.

usage: kernel_names.py input.elf image.img
"""
import importlib.util
import os
import struct
import sys

_SPEC = importlib.util.spec_from_file_location(
    'trace_names', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'trace_names.py'))
trace_names = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(trace_names)

PAGE = 4096
IMAGE_SIZE_AT = 16  # the header's image size (Linux Documentation/arch/arm64/booting.rst)
MAGIC_AT = 56  # the header's "ARM\x64"
MAGIC = b'ARM\x64'


class Refused(Exception):
    """The image cannot take its table: not an arm64 Image, or the table's place is not
    past the file's bytes on a page boundary."""


def with_names(elf, image):
    """`image` (the bytes of the .img made from the ELF image `elf`) with the table appended
    and the header's image size covering it; `image` unchanged when the ELF has no
    `__trace_names`."""
    _, _, image_start, names_at = trace_names.symbols(elf)
    if names_at is None:
        return image
    if image_start is None:
        raise Refused('no __image_start symbol')
    if image[MAGIC_AT:MAGIC_AT + len(MAGIC)] != MAGIC:
        raise Refused('no arm64 Image header')
    offset = names_at - image_start
    if offset % PAGE or offset < len(image):
        raise Refused('__trace_names is at %#x, not on a page past the file\'s %#x bytes'
                      % (offset, len(image)))
    names = trace_names.table(elf)
    padded = bytearray(image) + bytes(offset - len(image)) + names
    end = (len(padded) + PAGE - 1) // PAGE * PAGE
    struct.pack_into('<Q', padded, IMAGE_SIZE_AT, end)
    return bytes(padded)


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__.strip().splitlines()[-1])
    with open(argv[1], 'rb') as f:
        elf = f.read()
    with open(argv[2], 'rb') as f:
        image = f.read()
    try:
        out = with_names(elf, image)
    except (Refused, trace_names.Unreadable) as e:
        sys.exit('kernel_names: %s: %s' % (argv[2], e))
    if out is not image:
        with open(argv[2], 'wb') as f:
            f.write(out)


if __name__ == '__main__':
    main(sys.argv)
