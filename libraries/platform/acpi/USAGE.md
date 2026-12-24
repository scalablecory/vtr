# acpi: what a PC says about itself

You have a kernel on a PC and one processor running. How many more are there? Where is the
interrupt controller, and where does PCI begin? The firmware wrote the answers into
memory, in the ACPI tables, before it started you. This library finds them, checks them
and reads the ones that a kernel needs first, with no heap and no operating system.

It is for the start of an image. A program under Linux or Windows asks its system instead.

## A first program

To try it at a desk, you need the memory of a PC. Two files beside the program have some,
1008 bytes that the firmware of a virtual machine left behind, saved from QEMU. The
program takes them with the addresses that they were at:
`acpi_machine f5290 q35-rsdp.bin ffe23b4 q35-tables.bin`.

<!-- example: examples/acpi_machine.cpp -->
```cpp
// Says what a PC is made of, from the tables that its firmware left in memory. The memory is
// a copy, saved from a running machine: each piece of it is an address and a file.
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <vector>
#include <vtr/acpi/acpi.hpp>

namespace acpi = vtr::acpi;

struct piece {
  std::uint64_t address;
  std::vector<char> bytes;
};
std::vector<piece> memory;

// Where the program finds `size` bytes of the machine's memory; nullptr if they were not saved.
const std::byte* look(std::uint64_t address, std::size_t size) noexcept {
  for (const piece& p : memory)
    if (address >= p.address && address - p.address <= p.bytes.size() &&
        size <= p.bytes.size() - (address - p.address))
      return std::as_bytes(std::span(p.bytes)).data() + (address - p.address);
  return nullptr;
}

int main(int argc, char** argv) {
  for (int i = 1; i + 1 < argc; i += 2) {
    std::ifstream file(argv[i + 1], std::ios::binary);
    memory.push_back(
        {std::stoull(argv[i], nullptr, 16), {std::istreambuf_iterator<char>(file), {}}});
  }

  acpi::tables pc;
  if (memory.empty() || !pc.init(memory.front().address, look)) {
    std::println("no ACPI tables here");
    return 1;
  }

  const acpi::madt_info chips = pc.madt();
  std::println("{} processors", chips.processors);
  std::println("interrupts: local APIC at {:#x}, I/O APIC at {:#x}", chips.local_apic_address,
               chips.io_apic_address);

  const acpi::mcfg_window pci = pc.mcfg();
  std::println("PCI: buses {} to {}, their registers from {:#x}", pci.first_bus, pci.last_bus,
               pci.base);

  constexpr char names[][5] = {"HPET", "SRAT", "TPM2"};
  for (const auto& name : names)
    std::println("{}: {} bytes", name, pc.find(name).size());
}
```

<!-- output: examples/acpi_machine.out -->
```text
6 processors
interrupts: local APIC at 0xfee00000, I/O APIC at 0xfec00000
PCI: buses 0 to 255, their registers from 0xb0000000
HPET: 56 bytes
SRAT: 336 bytes
TPM2: 0 bytes
```

The machine was started with six processors, two sockets and two nodes of memory, and all
of that is in there. `look` stands for the way your image reaches memory at a physical
address. `init` starts from one address, that of the root pointer (the RSDP), and the
library finds the rest. Link `vtr::acpi`.

- `madt()` sums up the table of processors and interrupt controllers. It gives the first
  I/O APIC, and not the entries that move a legacy interrupt to another input. To route
  those, read the table yourself, as below for the SRAT; message interrupts need neither.
- `mcfg()` says where the registers of the PCI devices are. A device's function has 4 KiB
  of them, at `base + (bus << 20 | device << 15 | function << 12)`, whatever `first_bus`
  is, and only the buses from `first_bus` to `last_bus` are there. A large server has
  several PCI segments, and `mcfg(1)` asks for segment 1.
- `find("HPET")` gives the bytes of a table by its four letters, from its first letter on,
  or an empty span. `find("SSDT", 1)` gives the second of that name. One table is not in
  the list that it searches, the DSDT: its address is in the FADT, whose letters are
  `FACP`.

To make such files of another virtual machine with a BIOS, type
`pmemsave 0xe0000 0x20000 bios.bin` in QEMU's monitor and look for the text `RSD PTR ` in
the file. Its place there plus 0xe0000 is the first address that the program wants: save
36 bytes from it to a file of their own. 16 bytes into them is the address of the list of
tables, a 32-bit number, and 24 bytes in a 64-bit one on machines that have it. Save some
pages around that as the second file.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Start the other processors

A processor is started by its APIC id, and the ids need not count from 0 without gaps.
`processor_ids` fills your list with them and says how many it wrote. The first is the
processor that is running, which you name, so it takes one place. The others follow in the
order of the table, each once, for as long as there is room. A list that comes back full
may have left some out, and nothing else says so.

<!-- example: examples/acpi_processors.cpp#start -->
```cpp
// Prints the processors to start, with room for `most`; `boot` is the one that runs already.
void plan(const acpi::tables& pc, std::uint32_t boot, std::size_t most) {
  std::array<std::uint32_t, 64> ids;
  const unsigned count = pc.processor_ids(std::span(ids).first(most), boot);
  std::print("room for {:2}: {} is up, start", most, ids[0]);
  for (const auto id : std::span(ids).first(count).subspan(1))
    std::print(" {}", id);
  std::println("");
}
```

Memory is not equally far from all of them. Which is near to which is in the SRAT, and the
library does not read it for you. It gives you the checked bytes and `load`, which reads a
number through a pointer, aligned or not. The bounds are yours to check, as here:

<!-- example: examples/acpi_processors.cpp#entries -->
```cpp
// Calls f with each entry of a table. An entry begins with its type and its length.
void each_entry(std::span<const std::byte> table, std::size_t at, auto f) {
  while (at + 2 <= table.size()) {
    const auto length = std::to_integer<std::size_t>(table[at + 1]);
    if (length < 2 || length > table.size() - at)
      return; // damaged: what follows cannot be found
    f(std::to_integer<int>(table[at]), table.subspan(at, length));
    at += length;
  }
}

// Prints the memory and the running processors of each node, from the SRAT (ACPI 6.5, 5.2.16).
void nodes(const acpi::tables& pc) {
  const auto srat = pc.find("SRAT");
  each_entry(srat, 48, [&](int type, std::span<const std::byte> bank) {
    if (type != 1 || bank.size() < 40 || !(acpi::load<std::uint32_t>(bank.data() + 28) & 1))
      return; // not memory, or not in use
    const auto node = acpi::load<std::uint32_t>(bank.data() + 2);
    const auto base = acpi::load<std::uint64_t>(bank.data() + 8);
    const auto size = acpi::load<std::uint64_t>(bank.data() + 16);
    std::print("node {}: {:6} KiB at {:#9x}, processors", node, size >> 10, base);

    pc.for_each_processor([&](std::uint32_t id) {
      each_entry(srat, 48, [&](int kind, std::span<const std::byte> cpu) {
        if (kind != 0 || cpu.size() < 16 || !(acpi::load<std::uint32_t>(cpu.data() + 4) & 1))
          return; // not a processor with a small id, or not in use
        const auto high = acpi::load<std::uint32_t>(cpu.data() + 8) & 0xffff'ff00; // its node
        if (std::to_integer<std::uint32_t>(cpu[3]) == id &&
            (high | std::to_integer<std::uint32_t>(cpu[2])) == node)
          std::print(" {}", id);
      });
      return true; // go on to the next processor
    });
    std::println("");
  });
}
```

<!-- example: examples/acpi_processors.cpp#use -->
```cpp
plan(pc, 0, 64);
plan(pc, 4, 3); // started by hand on another one, and with little room
nodes(pc);
```

The last two lines of output are for the next section.

<!-- output: examples/acpi_processors.out -->
```text
room for 64: 0 is up, start 1 2 3 4 5
room for  3: 4 is up, start 0 1
node 0:    640 KiB at       0x0, processors 0 1 2 3
node 0: 130048 KiB at  0x100000, processors 0 1 2 3
node 1: 131072 KiB at 0x8000000, processors 4 5
one bit wrong: a table of 0 bytes, 0 processors in it
room for 64: 0 is up, start
```

The table of this machine has eight entries, two of them for processors that are not
plugged in, and `processor_ids` leaves those out. (Where firmware marks an empty place as
one that can be filled later, `madt().processors` counts it. The SRAT is no list of what
runs: here it names all eight. A processor whose id does not fit a byte has another type
of entry in the SRAT, 2, which this program passes over.)

## When it goes wrong

Firmware has bugs, so a table counts only if its checksum is right, each time that you
ask. The end of the program above turns over one bit of the table of processors, in the
bytes that `look` hands out:

<!-- example: examples/acpi_processors.cpp#damage -->
```cpp
tables[madt + 60] ^= 1; // one bit, in the table of processors
std::println("one bit wrong: a table of {} bytes, {} processors in it", pc.find("APIC").size(),
             pc.madt().processors);
plan(pc, 0, 64);
```

A table that is damaged is a table that is not there: `find` is empty, `madt()` is all
zeros, `mcfg().base` is 0. `processor_ids` still has the processor that you told it of, so
an image that starts what it lists comes up on one core rather than not at all. Look at
the zeros before you use an address: an I/O APIC at 0 is none.

The library does not say which of the two it was, damaged or never there. Nor does `init`,
which answers `false` for a bad root pointer and for a bad list of tables.

## Use it in an image

The function that you give to `init` is where your image says what memory it can read.
It is asked for the first 36 bytes of a table, then for the whole of it, and the address
comes from other memory whose checksum may be right and the number still wrong. So answer
`nullptr` for whatever is not mapped.

<!-- example: examples/acpi_image.cpp#image -->
```cpp
namespace acpi = vtr::acpi;

// This image has the first 4 GiB mapped, each address at itself.
const std::byte* mapped(std::uint64_t address, std::size_t size) noexcept {
  constexpr std::uint64_t end = std::uint64_t{4} << 30;
  return address < end && size <= end - address ? acpi::identity(address, size) : nullptr;
}

// `rsdp` is the pointer from UEFI's configuration table, or 0 on a machine without UEFI.
bool find_tables(acpi::tables& pc, std::uint64_t rsdp) {
  if (rsdp != 0)
    return pc.init(rsdp, mapped);
  for (std::uint64_t at = 0xe'0000; at < 0x10'0000; at += 16) // where a BIOS leaves it
    if (pc.init(at, mapped))
      return true;
  return false;
}
```

A test boots this in an x86-64 image on QEMU, with the pointer that UEFI gives. The search
is compiled and has not been booted. It is for a BIOS, and not for all of them: some leave
the pointer in the first KiB of the extended BIOS data area. An Arm server with UEFI has
the same tables, with its interrupt controller in entries that `madt()` does not read.

`acpi::identity` alone, which `init` takes when you give no function, reads any address
that a table holds. A wrong one then stops the machine, unless all of memory is mapped.

With the window from `mcfg()` mapped as device memory, `pci::ecam_access` of the library
`pci` reads the devices behind it.

The spans from `find` point into the firmware's memory, and `tables` reads it again for
each question. Copy what you want to keep before your allocator takes that memory over,
and ask `tables` nothing after that.

## Testing your program

The first program is the way to do it: save the memory of the machines that you care
about, and run your start-up code on each of them at your desk. `tables` holds nothing but
an address and a function, so a test can make one, spoil a byte and ask again, as above.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for a kernel that wants its processors and PCI on an x86-64 machine; this
repository's UEFI image starts its cores and finds its network card by it. For any other
table you get honest bytes and read them yourself.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::vector<piece> memory;` breaks 3: `look` is a plain function with no argument of
  yours, so what it reads has to be global. Wanted: a lambda that captures it.
- `constexpr char names[][5] = {"HPET", "SRAT", "TPM2"};` breaks 4: a program can ask for
  a table that it knows, and not which tables there are. Wanted:
  `for (auto table : pc) std::println("{}", table.name());`.
- `void each_entry(std::span<const std::byte> table, std::size_t at, auto f) {` breaks 4:
  the library walks its own tables this way, and everyone else writes it again. Wanted:
  `for (auto entry : acpi::entries(srat))`.
- `const auto node = acpi::load<std::uint32_t>(bank.data() + 2);` breaks 1: offsets out of
  the specification in the program. Wanted: `pc.memory_nodes()`.
- `for (std::uint64_t at = 0xe'0000; at < 0x10'0000; at += 16) // where a BIOS leaves it`
  breaks 1: every image for a BIOS writes this. Wanted: `pc.search(mapped)`.
- `const unsigned count = pc.processor_ids(std::span(ids).first(most), boot);` breaks 2: a
  list that is too small looks like one that just fits. Wanted: the number that there are,
  beside the list.
- "the first I/O APIC (further I/O APICs, overrides, NMI sources" breaks 4: a kernel that
  uses a legacy interrupt, a serial port's, cannot route it. Wanted:
  `pc.interrupt_input(4)`.
- `std::println("no ACPI tables here");` breaks 2: the program cannot say what was wrong.
  Wanted: `acpi::describe(tables.error())`.
