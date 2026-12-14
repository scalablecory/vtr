"""The type-info bytes in images, for type-info-sizes.md: the type-info objects (_ZTI),
their names (_ZTS), the __cxxabiv1 type-info classes' vtables, and the allocated section
bytes. usage: rtti_sizes.py ELF..."""
import subprocess
import sys


def symbol_bytes(elf):
    """Counts and bytes of the type-info symbols of `elf`."""
    listing = subprocess.run(['llvm-nm-20', '-S', elf], capture_output=True, text=True,
                             check=True).stdout
    totals = {'objects': [0, 0], 'names': [0, 0], 'class vtables': [0, 0]}
    for line in listing.splitlines():
        parts = line.split()
        if len(parts) != 4:
            continue
        size, name = int(parts[1], 16), parts[3]
        kind = ('objects' if name.startswith('_ZTI') else
                'names' if name.startswith('_ZTS') else
                'class vtables' if name.startswith('_ZTVN10__cxxabiv1') else None)
        if kind is not None:
            totals[kind][0] += 1
            totals[kind][1] += size
    return totals


def allocated_bytes(elf):
    """Bytes of the allocated sections with contents (no .bss)."""
    listing = subprocess.run(['llvm-readelf-20', '-S', '-W', elf], capture_output=True,
                             text=True, check=True).stdout
    total = 0
    for line in listing.splitlines():
        if ']' not in line:
            continue
        fields = line.split(']', 1)[1].split()
        if len(fields) >= 7 and fields[1] != 'NOBITS' and 'A' in fields[6]:
            total += int(fields[4], 16)
    return total


for path in sys.argv[1:]:
    parts = ', '.join(f'{kind} {count} ({size} B)'
                      for kind, (count, size) in symbol_bytes(path).items())
    print(f'{path}: allocated {allocated_bytes(path)} B; type-info {parts}')
