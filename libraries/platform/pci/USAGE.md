# pci: from "something is plugged in" to a device that works

A disk and a network card sit in their slots, and all that your kernel has is a way to
read 32 bits from a device's registers. This library does what comes next: it finds what
is there, behind each bridge, gives every device its addresses if the firmware has not,
starts it with its registers and its interrupts, and brings back a device that hangs. It
has no heap and no operating system under it, and it runs on your PC against a simulated
machine, so the slot with the oversized graphics card can be tested before anybody buys
one.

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
               device.vendor(), device.device_id(), describe(device.kind()));
    if (const auto buses = device.bridge())
      std::print(" to bus {}", buses->secondary);
    if (const auto link = pci::read_link(device))
      std::print(", x{} at {} GT/s", link->width, pci::speed_mtps(link->speed) / 1000.0);
    if (const auto msix = device.msix())
      std::print(", interrupts: {}", msix->table_size);
    std::println("");
  });
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the list cannot be written"), 1;
}
```

The file is of a virtual PC with a disk and a network card in its two slots, saved from
QEMU:

<!-- output: examples/pci_list.out -->
```text
00:00.0  8086:29c0  host bridge
00:02.0  1234:1111  display
00:03.0  1b36:000c  PCI bridge to bus 1, x1 at 2.5 GT/s, interrupts: 1
01:00.0  1b36:0010  NVMe disk, x1 at 2.5 GT/s, interrupts: 65
00:03.1  1b36:000c  PCI bridge to bus 2, x1 at 2.5 GT/s, interrupts: 1
02:00.0  8086:10d3  Ethernet card, x1 at 2.5 GT/s, interrupts: 5
00:1f.0  8086:2918  ISA bridge
00:1f.2  8086:2922  SATA controller
00:1f.3  8086:2930  device of another kind
```

Try your own PC: `sudo lspci -xxx > mine.txt` writes the file on Linux. (Without `sudo` it
has the first 64 bytes of each device, which say who it is, and not how fast.)

`enumerate` goes through the bridges as the firmware numbered them, up to eight deep. It
starts at bus 0. A large server has several such trees: for the others, give it the bus
where one begins, `enumerate(machine, 0x40, ...)`.

For each function you get a `device`. (A function is one device as software sees it; a
card may have up to eight.) `device.is(pci::kind::nvme)` asks what it is, by names for the
usual kinds, wide ones like `storage` too. `bridge()`, `msix()` and `msi()` give nothing
where the device has no such thing. For all else `read8`, `read16` and `read32` read a
register by its offset, and the names of the common ones are in `pci::reg`. Link
`vtr::pci`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give every device its address

A PC's firmware does this for you. On many boards nobody has: all bridges are closed, and
each device waits to be told where its registers are. What the devices ask for has to be
packed into one window of addresses, each piece aligned to its size, bridges around it.
`assign` does it in one call.

<!-- example: examples/pci_assign.cpp#assign -->
```cpp
board b;
build(b);
// The processor sees 256 MiB of PCI memory at 0x600000000; on the bus it is at 0xc0000000.
pci::host_bridge bridge;
bridge.add({vtr::bus_addr{0xc000'0000}, vtr::phys_addr{0x6'0000'0000}, 256u << 20});

std::array<pci::node, 16> room;
pci::topology_view found(room);
const auto result = pci::assign(b, pci::resources_of(bridge, 0, 255), found);
std::println("{} functions, {} of them bridges; {} without an address", result.functions,
             result.bridges, result.unassigned);
if (result.dropped != 0 || result.bus_overflow != 0)
  std::println("and more than `room` or the bus numbers have room for: they stay off");
for (const pci::node& n : found)
  if (!n.bridge())
    std::println("  {:02x}:{:02x}.{} {:04x}:{:04x} wants {} KiB: {}", n.addr.bus, n.addr.device,
                 n.addr.function, n.vendor, n.device_id, n.bar[0].size >> 10,
                 n.complete() ? "it has them" : "no room, leave it off");
```

<!-- output: examples/pci_assign.out -->
```text
4 functions, 2 of them bridges; 1 without an address
  01:00.0 1b36:0010 wants 16 KiB: it has them
  02:00.0 1002:67df wants 1048576 KiB: no room, leave it off
```

A `bus_addr` is an address as the devices count, a `phys_addr` one as the processor does.
They are two types because on many boards they are two numbers. 0 and 255 are the first
and the last bus number that it may give out. All of this is in `vtr/pci/topology.hpp`.
`room` is memory of yours, an entry of about 260 bytes for each function, bridges
included; when it is too small, `result.dropped` says so.

The graphics card wanted 1 GiB of a window of 256 MiB. It gets nothing, `complete()` says
so, and it stays off. The disk is not worse off for it, but only because the two are
behind different bridges. A bridge passes one block of addresses on to all that is behind
it; when that block does not fit, none of them gets an address. The bridges themselves are
on when `assign` returns.

Call `assign` once, before any driver runs. It turns every device off first, and gives the
addresses out anew. On a PC, where the firmware has done it, you do not need it, and a
screen that the firmware has set up may go dark if you call it.

The board is a simulated one, from the library's own test support. You say what is plugged
in, and it behaves as the hardware does: a device behind a bridge without a number does
not answer, and a BAR (one of the up to six regions of registers that a device has) tells
its size when it is asked the way the specification says. `add` takes the bridge above,
the device and function number, vendor, device and class, and a 1 for a bridge.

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
  b.pcie(disk, pci::port_type::endpoint);

  const auto graphics = b.add(slot2, 0, 0, 0x1002, 0x67df, 0x030000);
  b.bar(graphics, 0, 1u << 30, mem32);
  b.pcie(graphics, pci::port_type::endpoint);
}
```

## Start a device

A `pci::host` is the machine's PCI in one object: the way to the configuration registers,
the host bridge, a function that maps physical memory, and how the devices see your
memory. An image of this repository gets one from its platform,
`platform::pci_devices()`. Here it is made by hand, on a simulated board with one disk.

<!-- example: examples/pci_start.cpp#host -->
```cpp
std::array<std::uint32_t, 0x1000> disk_registers{}; // stands for what is at 0x600000000
disk_registers[2] = 0x1'0400;                       // NVMe 1.4
const auto map = [&](vtr::phys_addr at, std::uint64_t) -> volatile void* {
  return &disk_registers[(at.value - 0x6'0000'0000) / 4];
};
struct no_dma {}; // a machine has its machine::dma_domain here
pci::host pc(simulated.access(), bridge, map, no_dma{});

const auto place = pc.first(pci::kind::nvme);
if (!place)
  return 1;
auto disk = start_disk(pc, *place);
```

`first` finds a device, `all` goes through them in a `for` loop, and both also take a
function of your own that looks at the `device`. What a driver then does is three calls:

<!-- example: examples/pci_start.cpp#driver -->
```cpp
// Its registers can be used, its interrupt 0 goes to the processor, and it may use memory.
auto start_disk(auto& pc, pci::address place) {
  auto registers = pc.open(place, {.bar = 0, .least = 0x1000});
  const vtr::dma_addr interrupt_controller{0xfee0'0000}; // a PC's
  const auto how = pc.send_interrupts(place, interrupt_controller, 48);
  std::println("the disk is version {:#x}, and interrupts by {}",
               registers.template read<std::uint32_t>(8), describe(how));
  registers.start_dma();
  return registers;
}
```

`open` finds the registers, checks that there are as many as the driver needs, maps them,
and leaves interrupts and DMA off, whoever had the device before. If it cannot, it throws,
and `what` it says is a sentence for the person at the machine: "there is no device in
this place: is it plugged in?"

`send_interrupts` tells the disk to raise its interrupt by writing the number 48 to an
address. Which address and number they are is up to your interrupt controller, here those
of a PC. A fourth argument picks another of the device's interrupts. It says how the
device will do it, or `none`.

`start_dma` is last: from then on the disk reads and writes your memory. To stop a
device, first tell it to finish, in the way of its own registers, then call `stop_dma()`.

## Bring back a device that hangs

When a device does not answer any more, the port that it is plugged into can reset it. The
device comes back as after power on: no address, nothing turned on, no interrupts.
`reset_below` reads all that before, waits as long as the specification says for each
step, and writes it back, whoever had set it up, `assign` or a PC's firmware.

<!-- example: examples/pci_start.cpp#reset -->
```cpp
// It hangs. The port that it is plugged into resets it.
disk.stop_dma();
const auto port = pci::port_above(pc.function(*place));
if (!port)
  return 1;
std::array<pci::saved_function, 4> storage;
const auto now = [&] { return simulated.now; }; // microseconds
const auto sleep = [&](std::uint64_t us) { simulated.now += us; };
const auto reset = pci::reset_below(*port, storage, now, sleep);
std::println("after {} ms: {}", reset.took_us / 1000, describe(reset.state));
if (reset.complete())
  disk = start_disk(pc, *place);
```

<!-- output: examples/pci_start.out -->
```text
the disk is version 0x10400, and interrupts by MSI-X
after 102 ms: it answers
the disk is version 0x10400, and interrupts by MSI-X
```

**Everything behind the port is reset**, not only your disk, and nothing behind another
port. So stop the drivers of all that is there first, and start each of them again as at
the first time. `storage` needs an entry for the port and one for each function behind it.
Without enough of them nothing is reset, and the result says so.

Starting the driver again is not only for the driver's own registers. The table that says
where each MSI-X interrupt goes is inside the device, and it is empty now.
`send_interrupts` fills it again. `reset.empty_tables` counts the devices that this
concerns.

Not every device comes back. This is a card that takes its time, then a broken one, then
an empty slot:

<!-- example: examples/pci_reset.cpp#card -->
```cpp
board pc;
const auto port = pc.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
pc.pcie(port, pci::port_type::root_port);
const auto card = pc.add(port, 0, 0, 0x8086, 0x10d3, 0x020000);
pc.bar(card, 0, 0x20000, pci::testing::bar_kind::mem32);
pc.pcie(card, pci::port_type::endpoint);

pc.at(card).ready_after_reset = 250'000; // microseconds
```

<!-- example: examples/pci_reset.cpp#reset -->
```cpp
// Resets the port above `card`. A driver sleeps where this moves the simulated clock.
void revive(board& b, pci::device<board> card) {
  const auto port = pci::port_above(card);
  if (!port)
    return;                                   // on the first bus: there is no port to reset
  std::array<pci::saved_function, 8> storage; // the port, and seven functions behind it
  const auto did = pci::reset_below(
      *port, storage, [&] { return b.now; }, [&](std::uint64_t us) { b.now += us; });
  std::println("  after {} ms: {}", did.took_us / 1000, describe(did.state));
  if (did.complete())
    std::println("  its address is {:#x} again", card.read_bar(0).base.value);
}
```

<!-- example: examples/pci_reset.cpp#use -->
```cpp
const pci::device device(pc, {.bus = 1, .device = 0, .function = 0});
std::println("a card that needs 250 ms:");
revive(pc, device);

pc.at(card).ready_after_reset = 60'000'000;
std::println("a card that is broken:");
revive(pc, device);

pc.fail(card); // from now on it answers nothing, and its link is down
std::println("a card that was pulled out:");
revive(pc, device);
```

<!-- output: examples/pci_reset.out -->
```text
a card that needs 250 ms:
  after 252 ms: it answers
  its address is 0xc0000000 again
a card that is broken:
  after 1102 ms: it never got ready
a card that was pulled out:
  after 102 ms: no link, and there was none before
```

Each wait has a bound: 1 s for the link, 0.1 s that the specification asks for in any
case, and 1 s more for the card. Behind a switch the devices are asked a level at a time,
and each level gets as long. `state` speaks for the device directly behind the port,
`missing` counts all that did not come back, and `complete()` is true when nothing is
missing. If another card is in the slot now, it counts as missing, and gets none of the
old one's addresses.

`reset_below` blocks. A program with other work to do takes the same in steps,
`pci::subtree_reset`: `poll(now)` never waits and says when it wants to be called again.
Do call it until it is done: until then the port may hold the reset.

A device that is silent before the reset cannot be read any more, so it is not among those
that come back. For one that may fall silent, read it while it is well:
`pci::saved_functions` holds what `save(port)` has read, and `subtree_reset` takes it.
Save again after a driver has set something up, for what is written back is what was
there then.

All of this is in `vtr/pci/reset.hpp`.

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
    if (!card && device.is(pci::kind::network))
      card = device.addr();
  });
  return card;
}
```

A test boots this in a 64-bit Arm image on QEMU, and it finds the card there. Where the
window is, the machine says: `acpi::tables::mcfg()` of the library `acpi` finds it on a
PC, and the library `devicetree` on a board that has a tree. `ecam_access` wants the
address at which bus 0 is or would be.

## When it goes wrong

- **Nothing answers.** A function that is not there, or no longer, reads as all ones.
  `enumerate` leaves it out. In a driver at work, a register that is suddenly
  `0xffffffff` is most often a device that is gone; `device.vendor()` is then `0xffff`.
- **No address.** `result.unassigned` counts the BARs without one, and `complete()` is
  false for the devices that have them. `pc.open` refuses such a device: "the processor
  cannot reach the device's registers: did the firmware set it up?"
- **More devices than room.** `result.dropped` counts the functions that the topology had
  no place for, and `result.bus_overflow` the bridges that got no bus number. What is
  behind either of them is not counted at all. `result.complete()` is true when nothing is
  missing, addresses included.
- **No interrupts.** `send_interrupts` gives `none` for a device that can send none, or
  whose table is where it cannot be reached. Such a driver has to poll.
- **Errors on the link.** `read_errors` reads what a device has recorded, and
  `clear_errors` clears what was read, so that an error of another kind which came in
  between is there the next time. (There is one bit for each kind, and no count.) To have
  an interrupt instead of asking, call `enable_error_reporting` for the device and for
  each port above it, and set up the root port's own interrupt. For a root port that
  cannot raise one it returns false; go on asking there.

`read_bar` finds the size of a BAR by writing to it, with the device's decoding off for a
moment, and `open` and `send_interrupts` use it. That is for the start of a driver, and
not for a device at work. Nor does it have anything to say about a file, which takes no
writes.

## Testing your program

`vtr/pci/testing/sim_config.hpp` is a machine to plug things into, as above. A driver that
takes any `config_access`, a type with `read32` and `write32`, runs on it as it is, and
`access()` gives a copyable one for a `pci::host`. `b.fail(card)` makes a device disappear
for good, `b.now` is the clock, in microseconds, which only your test moves, and `b.set32`
writes any register that the builders do not know.

A reset goes back to the registers as they were when your program wrote its first one. To
play a firmware that has set something up, call `snapshot()` before you set it up with
`b.set32`.

It has the configuration registers of the devices, and not what is behind their BARs:
that part of a device is yours to model, for which there is the library `regs`.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for the PCI of an image: this repository's virtio, NVMe and Intel network
drivers start through it, on QEMU's PC and Arm machines. `reset_below` is new, and has
run against the simulated machine only. There is no hot plug and there are no virtual
functions, and a `pci::host` finds what is reached from bus 0.
