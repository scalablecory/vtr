# pci: from "something is plugged in" to a device that works

A disk and a network card sit in their slots, and all that your kernel has is a way to
read 32 bits from a device's registers. This library does what comes next: it finds what
is there, behind each bridge, gives every device its addresses if the firmware has not,
sets up interrupts, and brings back a device that hangs. It has no heap and no operating
system under it, and it runs on your PC against a simulated machine, so the slot with the
oversized graphics card can be tested before anybody buys one.

## A first program

This is a small `lspci`. The library asks for two functions, `read32` and `write32`, and
here they read a file.

<!-- example: examples/pci_list.cpp -->
```cpp
// Lists the PCI devices of a machine: who is there, behind which bridge, and how fast the link
// is. The machine is the file that `lspci -xxx` wrote on it.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/pcie.hpp>

namespace pci = vtr::pci;

// The way to the registers. Two functions are all that the library wants of it.
class saved_machine {
public:
  explicit saved_machine(std::istream& in) {
    std::vector<unsigned>* registers = nullptr;
    for (std::string line; std::getline(in, line);) {
      unsigned domain = 0, bus = 0, device = 0, function = 0; // a machine with several says which
      if (std::sscanf(line.c_str(), "%x:%x.%x", &bus, &device, &function) == 3 ||
          std::sscanf(line.c_str(), "%x:%x:%x.%x", &domain, &bus, &device, &function) == 4) {
        registers = domain == 0 ? &functions_[bus << 8 | device << 3 | function] : nullptr;
      } else if (registers) {
        std::istringstream bytes(line.substr(line.find(':') + 1));
        for (unsigned byte = 0; bytes >> std::hex >> byte;)
          registers->push_back(byte);
      }
    }
  }

  std::uint32_t read32(pci::address a, std::uint16_t offset) const {
    const auto found = functions_.find(unsigned{a.bus} << 8 | a.device << 3 | a.function);
    if (found == functions_.end() || offset + 4u > found->second.size())
      return 0xffff'ffff; // as when nothing answers
    const unsigned* byte = &found->second[offset];
    return byte[0] | byte[1] << 8 | byte[2] << 16 | byte[3] << 24;
  }
  void write32(pci::address, std::uint16_t, std::uint32_t) {} // it is only a file
  bool empty() const { return functions_.empty(); }

private:
  std::map<unsigned, std::vector<unsigned>> functions_;
};

std::string_view kind(std::uint8_t class_code) {
  switch (class_code) {
  case 0x01:
    return "storage";
  case 0x02:
    return "network";
  case 0x03:
    return "display";
  case 0x06:
    return "bridge";
  default:
    return "other";
  }
}

int main(int argc, char** argv) {
  std::ifstream file(argc == 2 ? argv[1] : "");
  saved_machine machine(file);
  if (machine.empty()) {
    std::println("usage: pci_list FILE, with what lspci -xxx has written");
    return 1;
  }

  pci::enumerate(machine, [](pci::device<saved_machine>& device) {
    const pci::address at = device.addr();
    std::print("{:02x}:{:02x}.{}  {:04x}:{:04x}  {}", at.bus, at.device, at.function,
               device.vendor(), device.device_id(), kind(device.class_code()));
    if (device.header_type() == 1)
      std::print(" to bus {}", device.read8(pci::reg::secondary_bus));
    if (const auto link = pci::read_link(device))
      std::print(", x{} at {} GT/s", link->width, pci::speed_mtps(link->speed) / 1000.0);
    if (pci::msix_info vectors; device.read_msix(vectors))
      std::print(", interrupts: {}", vectors.table_size);
    std::println("");
  });
}
```

The file is of a virtual PC with a disk and a network card in its two slots, saved from
QEMU:

<!-- output: examples/pci_list.out -->
```text
00:00.0  8086:29c0  bridge
00:02.0  1234:1111  display
00:03.0  1b36:000c  bridge to bus 1, x1 at 2.5 GT/s, interrupts: 1
01:00.0  1b36:0010  storage, x1 at 2.5 GT/s, interrupts: 65
00:03.1  1b36:000c  bridge to bus 2, x1 at 2.5 GT/s, interrupts: 1
02:00.0  8086:10d3  network, x1 at 2.5 GT/s, interrupts: 5
00:1f.0  8086:2918  bridge
00:1f.2  8086:2922  storage
00:1f.3  8086:2930  other
```

Try your own PC: `sudo lspci -xxx > mine.txt` writes the file on Linux. (Without `sudo` it
has the first 64 bytes of each device, which say who it is, and not how fast.)

`enumerate` starts at bus 0 and goes through the bridges as the firmware numbered them, up
to eight deep. A large server has several such trees, and it sees one. For each function
you get a
`device`: `read8`, `read16` and `read32` read a register by its offset, the names of the
usual ones are in `pci::reg`, and the calls above find what is in a list of capabilities
for you. Link `vtr::pci`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give every device its address

A PC's firmware does this for you. On many boards nobody has: all bridges are closed, and
each device waits to be told where its registers are. What the devices ask for has to be
packed into one window of addresses, each piece aligned to its size, bridges around it.
`assign` does it in one call.

<!-- example: examples/pci_assign.cpp#assign -->
```cpp
// The processor sees 256 MiB of PCI memory at 0x600000000; on the bus it is at 0xc0000000.
pci::host_bridge host_bridge() {
  pci::host_bridge host;
  host.add({vtr::bus_addr{0xc000'0000}, vtr::phys_addr{0x6'0000'0000}, 256u << 20});
  return host;
}

void assign(board& b, const pci::host_bridge& host, pci::topology_view& found) {
  const auto result = pci::assign(b, pci::resources_of(host, 0, 255), found);
  std::println("{} functions, {} of them bridges; {} without an address", result.functions,
               result.bridges, result.unassigned);
  if (result.dropped != 0 || result.bus_overflow != 0)
    std::println("and more than `found` or the bus numbers have room for: they stay off");
  for (const pci::node& n : found)
    if (!n.bridge())
      std::println("  {:02x}:{:02x}.{} {:04x}:{:04x} wants {} KiB: {}", n.addr.bus, n.addr.device,
                   n.addr.function, n.vendor, n.device_id, n.bar[0].size >> 10,
                   n.complete() ? "it has them" : "no room, leave it off");
}
```

A `bus_addr` is an address as the devices count, a `phys_addr` one as the processor does.
They are two types because on many boards they are two numbers. 0 and 255 are the first
and the last bus number that it may give out. All of this is in `vtr/pci/topology.hpp`,
and a `pci::topology<16>` has room for sixteen functions, bridges included.

With that, a driver finds its device and starts it. A device has up to six regions of
registers, its BARs; the NVMe disk has all in the first, the table of its interrupts
included.

<!-- example: examples/pci_assign.cpp#driver -->
```cpp
// Gets the NVMe disk ready to work: its registers, one interrupt, and leave to read and write
// memory. Returns the physical address of the registers, or nothing. `map` makes them usable.
std::optional<vtr::phys_addr> start_disk(board& b, const pci::host_bridge& host,
                                         const pci::topology_view& found, auto map) {
  for (const pci::node& n : found) {
    if (n.class_code != 0x010802 || !n.complete())
      continue;
    pci::device device(b, n.addr);
    const pci::bar bar = device.read_bar(0);
    const auto registers = host.to_phys(bar.base, bar.size);
    pci::msix_info msix;
    if (!registers || !device.read_msix(msix) || msix.table_bar != 0 || !msix.table_fits(bar))
      continue;
    device.set_command(pci::cmd::memory | pci::cmd::bus_master);
    pci::write_msix_entry(map(*registers + msix.table_offset), 0, 0xfee0'0000, 48);
    device.enable_msix(msix, true);
    return registers;
  }
  return std::nullopt;
}
```

The last arguments of `write_msix_entry` are an address and a number: the disk raises its
interrupt 0 by writing that number there. Which ones they are is up to your interrupt
controller, here those of a PC. For another interrupt, call it again with the next number
in the place of the 0. `map` gets the physical address of the table and returns a
`volatile std::uint32_t*` to it; the device's own registers are for your driver to map. A
network card often has its table in another BAR: read that one with
`read_bar(msix.table_bar)`, and give it to `host.to_phys` and to `table_fits`.

To stop a device, first tell it to finish, in the way of its own registers. Then
`set_command(0, pci::cmd::bus_master)` takes your memory away from it (the second argument
is what to turn off), and `enable_msix(msix, false)` its interrupts.

The board is a simulated one, from the library's own test support. You say what is plugged
in, and it behaves as the hardware does: a device behind a bridge without a number does
not answer, and a BAR tells its size when it is asked the way the specification says.
`add` takes the bridge above, the device and function number, vendor, device and class,
and a 1 for a bridge. `msix` takes how many interrupts, then a BAR and an offset for the
table, and the same for the list of pending ones.

<!-- example: examples/pci_assign.cpp#board -->
```cpp
using board = pci::testing::sim_config<8>; // room for eight functions

// Two slots: a disk in the first; in the second a graphics card that wants 1 GiB.
void build(board& b) {
  using enum pci::testing::bar_kind;
  const auto slot1 = b.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  const auto slot2 = b.add(board::none, 2, 0, 0x1b36, 0x000c, 0x060400, 1);
  for (const auto slot : {slot1, slot2})
    b.pcie(slot, pci::port_type::root_port);

  const auto disk = b.add(slot1, 0, 0, 0x1b36, 0x0010, 0x010802);
  b.bar(disk, 0, 0x4000, mem64);
  b.msix(disk, 65, 0, 0x2000, 0, 0x3000); // the table of 65 interrupts, in BAR 0
  b.pcie(disk, pci::port_type::endpoint);

  const auto graphics = b.add(slot2, 0, 0, 0x1002, 0x67df, 0x030000);
  b.bar(graphics, 0, 1u << 30, mem32);
  b.pcie(graphics, pci::port_type::endpoint);
}
```

<!-- example: examples/pci_assign.cpp#use -->
```cpp
board b;
build(b);
const pci::host_bridge host = host_bridge();
pci::topology<16> found;
assign(b, host, found);

std::array<volatile std::uint32_t, 65 * 4> table{}; // stands for the disk's own
const auto registers = start_disk(b, host, found, [&](vtr::phys_addr) { return table.data(); });
if (registers)
  std::println("the disk: registers at {:#x}, interrupt 0 writes {} to {:#x}", registers->value,
               std::uint32_t{table[2]}, std::uint32_t{table[0]});
```

<!-- output: examples/pci_assign.out -->
```text
4 functions, 2 of them bridges; 1 without an address
  01:00.0 1b36:0010 wants 16 KiB: it has them
  02:00.0 1002:67df wants 1048576 KiB: no room, leave it off
the disk: registers at 0x600000000, interrupt 0 writes 48 to 0xfee00000
```

The graphics card wanted 1 GiB of a window of 256 MiB. It gets nothing, `complete()` says
so, and it stays off. The disk is not worse off for it, but only because the two are
behind different bridges. A bridge passes one block of addresses on to all that is behind
it; when that block does not fit, none of them gets an address. The bridges themselves are
on when `assign` returns.

Call `assign` once, before any driver runs. It turns every device off first, and gives the
addresses out anew. On a PC, where the firmware has done it, you do not need it, and a
screen that the firmware has set up may go dark if you call it.

## Bring back a device that hangs

When a device does not answer any more, the port that it is plugged into can reset it. The
reset takes a while, the specification says how long to wait for what, and the device
comes back as after power on: no address, nothing turned on, no interrupts.

The simulated card says how long it takes. `snapshot`, once for the whole board and before
`assign`, records what a reset goes back to. Without it a reset leaves registers that are
all 0, the vendor's too. (The reset itself is in `vtr/pci/pcie.hpp`.)

<!-- example: examples/pci_reset.cpp#card -->
```cpp
board pc;
const auto port = pc.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
pc.pcie(port, pci::port_type::root_port);
const auto card = pc.add(port, 0, 0, 0x8086, 0x10d3, 0x020000);
pc.bar(card, 0, 0x20000, pci::testing::bar_kind::mem32);
pc.pcie(card, pci::port_type::endpoint);
pc.snapshot(); // a reset brings back these registers

pc.at(card).ready_after_reset = 250'000; // microseconds
```

`revive` gets the topology that `assign` has filled, and the card's place in it:

<!-- example: examples/pci_reset.cpp#use -->
```cpp
const auto at = found.find({.bus = 1, .device = 0, .function = 0});
if (!at)
  return 1;
std::println("a card that needs 250 ms:");
revive(pc, found, *at);

pc.at(card).ready_after_reset = 60'000'000;
std::println("a card that is broken:");
revive(pc, found, *at);

pc.fail(card); // from now on it answers nothing, and its link is down
std::println("a card that was pulled out:");
revive(pc, found, *at);
```

<!-- example: examples/pci_reset.cpp#reset -->
```cpp
std::string_view text_of(pci::reset_state state) {
  switch (state) {
  case pci::reset_state::done:
    return "it answers";
  case pci::reset_state::no_device:
    return "no link, and there was none before";
  case pci::reset_state::link_down:
    return "the link did not come back";
  case pci::reset_state::timed_out:
    return "it never got ready";
  default:
    return "still going on";
  }
}

// Resets the port that a card is plugged into, and programs again all that is behind it. A
// driver sleeps where this moves the simulated clock.
bool revive(board& b, const pci::topology_view& found, std::size_t card) {
  const std::size_t port = found[card].parent;
  if (port == pci::node::none)
    return false; // on the first bus: there is no port to reset
  const std::uint64_t start = b.now;
  pci::secondary_reset reset(pci::device(b, found[port].addr), b.now);
  while (const auto next = reset.poll(b.now))
    b.now = *next;
  std::println("  after {} ms: {}", (b.now - start) / 1000, text_of(reset.state()));
  if (reset.state() != pci::reset_state::done)
    return false;

  pci::device device(b, found[card].addr);
  std::println("  its address is {:#x}", device.read_bar(0).base.value);
  pci::subtree_restore restoring(b, found, port, b.now);
  while (const auto next = restoring.poll(b.now))
    b.now = *next;
  std::println("  restored: {:#x}, {} missing", device.read_bar(0).base.value, restoring.missing());
  return restoring.missing() == 0;
}
```

<!-- output: examples/pci_reset.out -->
```text
a card that needs 250 ms:
  after 252 ms: it answers
  its address is 0x0
  restored: 0xc0000000, 0 missing
a card that is broken:
  after 1102 ms: it never got ready
a card that was pulled out:
  after 102 ms: no link, and there was none before
```

`poll` never waits. It says when it wants to be called again, so your program can do other
work in between, but do call it until it is done: until then the port may hold the reset.
Each of its waits has a bound: 1 s for the link, 0.1 s that the specification asks for in
any case, and 1 s more for the card. `reset_secondary_bus` is the same in one call that
blocks, for a program that has nothing else to do.

Everything behind the port is reset, and nothing behind another one. So stop the drivers
of all that is there first. `subtree_restore` gives back the addresses, turns the bridges
on with their bus numbers, and leaves the devices turned off; their drivers then start
them from the beginning, interrupts included. (`restore_subtree` is the same in one call
that blocks.)

`done` speaks for the device directly behind the port. When that is a switch, the devices
behind it may need longer, and cannot even be asked before the switch has its bus numbers
again. So `subtree_restore` goes down a level at a time, and gives the devices of each up
to 1 s to answer. `missing()` counts those that never did: they have no address, and the
rest has. Without a switch, as here, it is done at once.

It needs the topology that `assign` has filled. Where the firmware gave the addresses,
read the bus numbers, windows and BARs before the reset, and write them back yourself.

## Use it in an image

On a machine with PCI Express, the registers of all devices are in one window of memory,
4 KiB for each function. `ecam_access` is the way to them:

<!-- example: examples/pci_image.cpp#image -->
```cpp
namespace pci = vtr::pci;

// The network card, if there is one. `window` is where the image mapped the registers of bus 0
// and of the buses after it, as device memory.
std::optional<pci::address> find_network_card(volatile std::uint32_t* window, unsigned buses) {
  pci::ecam_access access{window, buses};
  std::optional<pci::address> card;
  pci::enumerate(access, [&](pci::device<pci::ecam_access>& device) {
    if (!card && device.class_code() == 0x02)
      card = device.addr();
  });
  return card;
}
```

A test boots this in a 64-bit Arm image on QEMU, and it finds the card there. Where the
window is, the machine says: `acpi::tables::mcfg()` of the library `acpi` finds it on a
PC, and the library `devicetree` on a board that has a tree. `ecam_access` wants the
address at which bus 0 is or would be. If the buses do not start at 0, `enumerate` finds
nothing, because it begins at bus 0; `assign` begins where you say.

## When it goes wrong

- **Nothing answers.** A function that is not there, or no longer, reads as all ones.
  `enumerate` leaves it out. In a driver at work, a register that is suddenly
  `0xffffffff` is most often a device that is gone; `device.vendor()` is then `0xffff`.
- **No address.** `result.unassigned` counts the BARs without one, and `complete()` is
  false for the devices that have them. Do not turn such a device on: it would answer at
  whatever address its BAR holds.
- **More devices than room.** `result.dropped` counts the functions that the topology had
  no place for, and `result.bus_overflow` the bridges that got no bus number. What is
  behind either of them is not counted at all. `result.complete()` is true when nothing is
  missing, addresses included.
- **An interrupt table that is not there.** `read_msix` copies what the device says of
  itself, and `table_fits` tells whether that lies inside the BAR. Ask before you write to
  the table.
- **Errors on the link.** `read_errors` reads what a device has recorded, and
  `clear_errors` clears what was read, so that an error of another kind which came in
  between is there the next time. (There is one bit for each kind, and no count.) To have
  an interrupt instead of asking, call `enable_error_reporting` for the device and for
  each port above it, and set up the root port's own interrupt. For a root port that
  cannot raise one it returns false; go on asking there.

`read_bar` finds the size of a BAR by writing to it, with the device's decoding off for a
moment. That is for the start of a driver, and not for a device at work; where you have a
topology, its `node::bar` holds the answer already, as an address on the bus. Nor does it
have anything to say about a file, which takes no writes.

## Testing your program

`vtr/pci/testing/sim_config.hpp` is a machine to plug things into, as above. A driver that
takes any `config_access`, a type with `read32` and `write32`, runs on it as it is.
`b.fail(card)` makes a device disappear for good, `b.now` is the clock, in microseconds,
which only your test moves, and `b.set32` writes any register that the builders do not
know. It has the configuration registers of the devices, and not what is behind their
BARs: that part of a device is yours to model, for which there is the library `regs`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for the PCI of an image: this repository's virtio, NVMe and Intel network
drivers start through it, on QEMU's PC and Arm machines. It has no hot plug and no
virtual functions, and what a specification numbers, your program still sees as numbers.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::string_view kind(std::uint8_t class_code) {` breaks 4: each listing has this
  table, and each driver compares with a number out of it. Wanted: `device.kind()` and
  `pci::kind::nvme`.
- `std::print(" to bus {}", device.read8(pci::reg::secondary_bus));` breaks 2: a question
  about the machine asked as an offset. Wanted: `device.bridge()->secondary`.
- `if (pci::msix_info vectors; device.read_msix(vectors))` breaks 2: an out-parameter
  where `read_link` returns an optional. Wanted: `if (const auto msix = device.msix())`.
- `if (!registers || !device.read_msix(msix) || msix.table_bar != 0 || !msix.table_fits(bar))`
  breaks 1: four questions that every driver has to know and ask. Wanted:
  `pci::open(device, host, map)`, which gives mapped registers and interrupts, or a reason.
- `pci::subtree_restore restoring(b, found, port, b.now);` breaks 4: a reset that is not
  followed by this leaves the devices without addresses, and where the firmware gave them
  there is no topology to restore from. Wanted: one reset that saves and restores, with
  the interrupts too.
- `pci::topology<16> found;` breaks 1: how many devices a machine has is what the program
  wanted to find out. Wanted: a topology on memory of the caller's, or one that grows.
- `pc.snapshot(); // a reset brings back these registers` breaks 5: a board without it
  comes back from a reset with vendor 0, and each reset on it times out. Wanted: registers
  kept from the building.
- `pci::enumerate(access, [&](pci::device<pci::ecam_access>& device) {` breaks 4: it
  begins at bus 0, where a second host bridge has nothing. Wanted: the first bus as an
  argument.
- Held by the release check: `tests/pcie_test.cpp`, `tests/topology_test.cpp`.
