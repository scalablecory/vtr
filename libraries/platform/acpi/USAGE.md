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
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <print>
#include <span>
#include <sstream>
#include <string>
#include <vtr/acpi/acpi.hpp>

namespace acpi = vtr::acpi;

int main(int argc, char** argv) {
  if (argc < 3 || argc % 2 == 0) {
    std::println("usage: acpi_machine ADDRESS FILE [ADDRESS FILE]...");
    return 1;
  }
  std::map<std::uint64_t, std::string> memory;
  for (int i = 1; i < argc; i += 2) {
    char* end = argv[i];
    const std::uint64_t address = std::strtoull(argv[i], &end, 16);
    if (end == argv[i] || *end != '\0') {
      std::println("{}: not an address, such as f5290", argv[i]);
      return 1;
    }
    std::ostringstream bytes;
    if (!(bytes << std::ifstream(argv[i + 1], std::ios::binary).rdbuf())) {
      std::println("{}: cannot be read, or is empty", argv[i + 1]);
      return 1;
    }
    memory[address] = bytes.str();
  }

  // Where the program finds `size` bytes of the machine's memory; null if they were not saved.
  acpi::basic_tables pc([&](std::uint64_t address, std::size_t size) -> const std::byte* {
    auto piece = memory.upper_bound(address);
    if (piece == memory.begin())
      return nullptr;
    --piece;
    const auto bytes = std::as_bytes(std::span(piece->second));
    const std::uint64_t at = address - piece->first;
    return at <= bytes.size() && size <= bytes.size() - at ? bytes.data() + at : nullptr;
  });

  // A BIOS leaves the root pointer below 1 MiB; UEFI says where it is.
  std::uint64_t root = 0;
  for (const auto& [address, bytes] : memory)
    if (const auto found = acpi::search(std::as_bytes(std::span(bytes)), address))
      root = *found;
  if (const auto ready = pc.init(root); !ready) {
    std::println("{}", describe(ready.error()));
    return 1;
  }

  for (const acpi::table table : pc)
    std::println("{}: {} bytes", table.name(), table.bytes().size());

  for (const acpi::memory_piece piece : pc.memory_nodes()) {
    std::print("node {}: {} KiB at {:#x}, processors", piece.node, piece.size >> 10, piece.address);
    for (const acpi::processor cpu : pc.processor_nodes())
      if (cpu.node == piece.node)
        std::print(" {}", cpu.id);
    std::println("");
  }

  if (const auto input = pc.interrupt_input(4))
    std::println("the first serial port: input {} of the I/O APIC at {:#x}, {}", input->pin,
                 input->io_apic, input->level ? "level" : "edge");
  if (const acpi::mcfg_window pci = pc.mcfg(); pci.base != 0)
    std::println("PCI: buses {} to {}, their registers from {:#x}", pci.first_bus, pci.last_bus,
                 pci.base);
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
}
```

<!-- output: examples/acpi_machine.out -->
```text
FACP: 244 bytes
APIC: 176 bytes
HPET: 56 bytes
SRAT: 336 bytes
MCFG: 60 bytes
WAET: 40 bytes
node 0: 640 KiB at 0x0, processors 0 1 2 3
node 0: 130048 KiB at 0x100000, processors 0 1 2 3
node 1: 131072 KiB at 0x8000000, processors 4 5 6 7
the first serial port: input 4 of the I/O APIC at 0xfec00000, edge
PCI: buses 0 to 255, their registers from 0xb0000000
```

The machine was started with six processors, two sockets and two nodes of memory. The
lambda stands for the way your image reaches memory at a physical address. `init` starts
from one address, that of the root pointer (the RSDP), and the library finds the rest.
Link `vtr::acpi`.

- A loop over `pc` gives each table that is whole. One table is not in the list that it
  goes through, the DSDT: its address is in the FADT, whose letters are `FACP`.
- `memory_nodes()` and `processor_nodes()` say what is near to what. Memory is in pieces,
  and a node can have several. `processor_nodes()` is no list of the processors that run:
  here it names two that are not plugged in, 6 and 7. The next section has that list.
- `interrupt_input(4)` says which input of which I/O APIC a legacy interrupt, 0 to 15,
  arrives at, whether it is an edge or a level, and whether it is active low. The timer,
  interrupt 0, is at input 2 of most PCs, and that is taken into account. Message
  interrupts need none of this.
- `mcfg()` says where the registers of the PCI devices are. A device's function has 4 KiB
  of them, at `base + (bus << 20 | device << 15 | function << 12)`, whatever `first_bus`
  is, and only the buses from `first_bus` to `last_bus` are there. A large server has
  several PCI segments, and `mcfg(1)` asks for segment 1.
- `find("HPET")` gives the bytes of a table by its four letters, from its first letter on,
  or an empty span. `find("SSDT", 1)` gives the second of that name.
- `madt()` sums up the table of processors and interrupt controllers: how many
  processors, and where the local APIC and the first I/O APIC have their registers.

To make such files of another virtual machine with a BIOS, type
`pmemsave 0xe0000 0x20000 bios.bin` in QEMU's monitor. That is the first file, at e0000,
and the program finds the root pointer in it. Behind the text `RSD PTR ` in the file, 16
bytes from its beginning, is the address of the list of tables, a 32-bit number, and 24
bytes from there a 64-bit one on machines that have it. Save some pages around that as the
second file.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Start the other processors

A processor is started by its APIC id, and the ids need not count from 0 without gaps.
`list_processors` fills your array with them. The first is the processor that is running,
which you name, so it takes one place. The others follow in the order of the table, each
once, for as long as there is room.

<!-- example: examples/acpi_processors.cpp#start -->
```cpp
// Prints the processors to start, with room for `most`; `boot` is the one that runs already.
void plan(const acpi::tables& pc, std::uint32_t boot, std::size_t most) {
  std::array<std::uint32_t, 64> ids;
  const auto [listed, complete] = pc.list_processors(std::span(ids).first(most), boot);
  std::print("{} is up, start", listed[0]);
  for (const std::uint32_t id : listed.subspan(1))
    std::print(" {}", id);
  std::println("{}", complete ? "" : ", and there may be more");
}
```

`complete` is false when there was no room for all, and also when the table is missing or
damaged, because then nobody knows.

A table has more in it than the library reads for you. The tables of processors ("APIC")
and of nodes ("SRAT") are lists of records, and `entries` goes through them. A record is
its type and its bytes, which are all there. What is at which place is in the
specification, and `load` reads a number there, aligned or not. How long a record of a
type is, you check yourself, as here:

<!-- example: examples/acpi_processors.cpp#entries -->
```cpp
// Prints where a non-maskable interrupt reaches the processors (ACPI 6.5, 5.2.12.7).
void non_maskable(const acpi::tables& pc) {
  for (const acpi::entry record : acpi::entries(pc.find("APIC")))
    if (record.type == 4 && record.bytes.size() >= 6) {
      const auto processor = acpi::load<std::uint8_t>(&record.bytes[2]); // 255: each of them
      const auto input = acpi::load<std::uint8_t>(&record.bytes[5]);
      std::println("non-maskable: LINT{} of processor {}", input, processor);
    }
}
```

<!-- example: examples/acpi_processors.cpp#use -->
```cpp
plan(pc, 0, 64);
plan(pc, 4, 3); // started by hand on another one, and with little room
non_maskable(pc);
```

The last two lines of output are for the next section.

<!-- output: examples/acpi_processors.out -->
```text
0 is up, start 1 2 3 4 5
4 is up, start 0 1, and there may be more
non-maskable: LINT1 of processor 255
one bit wrong: a table of 0 bytes, 0 processors in it
0 is up, start, and there may be more
```

The table of this machine has eight entries, two of them for processors that are not
plugged in, and `list_processors` leaves those out. (Where firmware marks an empty place
as one that can be filled later, `madt().processors` counts it.)

For another table with such records, give `entries` the place where they begin as well:
`acpi::entries(table, 48)`.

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
zeros, `mcfg().base` is 0, and a loop does not come to it. `list_processors` still has the
processor that you told it of, so an image that starts what it lists comes up on one core
rather than not at all. Look at the zeros before you use an address: an I/O APIC at 0 is
none.

The library does not say which of the two it was, damaged or never there. `init` does say
why there are no tables at all: no root pointer, a damaged one, or a bad list of tables.

## Use it in an image

The function that you give to `init` is where your image says what memory it can read.
It is asked for the first 36 bytes of a table, then for the whole of it, and the address
comes from other memory whose checksum may be right and the number still wrong. So answer
`nullptr` for whatever is not mapped. If a plain function is all you need, as here, the
type is `acpi::tables`, and you can name it in a header. With a lambda it is
`basic_tables`, as in the first program. Neither may throw.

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
  if (rsdp == 0) { // look where a BIOS leaves it
    const std::span bios(mapped(0xe'0000, 0x2'0000), 0x2'0000);
    rsdp = acpi::search(bios, 0xe'0000).value_or(0);
  }
  return pc.init(rsdp, mapped).has_value(); // `describe(error)` says what is wrong
}
```

A test boots this in an x86-64 image on QEMU, with the pointer that UEFI gives. The search
is compiled and has not been booted. It is for a BIOS, and not for all of them: some leave
the pointer in the first KiB of the extended BIOS data area. An Arm server with UEFI has
the same tables, with its processors and its interrupt controller in records that this
library does not read: go through them with `entries`.

`acpi::identity` alone, which `init` takes when you give no function, reads any address
that a table holds. A wrong one then stops the machine, unless all of memory is mapped.

With the window from `mcfg()` mapped as device memory, `pci::ecam_access` of the library
`pci` reads the devices behind it.

`interrupt_input` gives the address of the I/O APIC and the number of its input, and not
whether the chip has that many: its version register says how many it has.

The spans from `find` point into the firmware's memory, and `tables` reads it again for
each question. Copy what you want to keep before your allocator takes that memory over,
and ask `tables` nothing after that.

## Testing your program

The first program is the way to do it: save the memory of the machines that you care
about, and run your start-up code on each of them at your desk. `tables` holds nothing but
an address and a function, so a test can make one, spoil a byte and ask again, as above.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for a kernel that wants its processors, its nodes and PCI on an x86-64
machine; this repository's UEFI image starts its cores and finds its network card by it.
The nodes, the inputs of interrupts and the search have read the tables of one QEMU
machine and made-up ones, and no image uses them yet. For any other table you get honest
bytes and read them yourself.
