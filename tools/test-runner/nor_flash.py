"""The NOR flash image of qemu_run.py's --flash-check: what is in it before the guest runs, and
what the guest must have left in it. The guest's side is
platforms/riscv32-virt/demo/flash_check.hpp: change both."""

MIB = 1 << 20
OLD = 0x5a  # every byte before the run
SECTOR = 4096
# The sectors the guest erases, one of them past what three address bytes reach. In each it
# programs DATA_BYTES at DATA_AT, over the ends of three pages.
SECTORS = (0x10000, 0x1235000)
DATA_AT, DATA_BYTES = 0x80, 600


def data_of(sector):
    """What the guest programs into the sector at this address."""
    return bytes((i * 7 + (sector >> 12)) & 0xff for i in range(DATA_BYTES))


def write_before(path, mib):
    """A flash of `mib` MiB (QEMU wants the part's exact size) that holds old data."""
    with open(path, 'wb') as f:
        for _ in range(mib):
            f.write(bytes([OLD]) * MIB)


def expected_after(mib):
    flash = bytearray([OLD]) * (mib * MIB)
    for at in SECTORS:
        flash[at:at + SECTOR] = b'\xff' * SECTOR
        flash[at + DATA_AT:at + DATA_AT + DATA_BYTES] = data_of(at)
    return bytes(flash)


def problem_after(path, mib):
    """None when the file holds what the guest must have left, or where it first differs."""
    with open(path, 'rb') as f:
        got = f.read()
    want = expected_after(mib)
    if got == want:
        return None
    if len(got) != len(want):
        return 'the flash has %d bytes, not %d' % (len(got), len(want))
    at = next(i for i, (a, b) in enumerate(zip(got, want)) if a != b)
    return 'the flash at 0x%x is %02x, not %02x' % (at, got[at], want[at])
