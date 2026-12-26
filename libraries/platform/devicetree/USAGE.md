# devicetree: ask the board what it is

One image is to run on a Raspberry Pi 3, a Pi 4 and an emulator. Their serial ports sit at
three addresses, on two kinds of interrupt controller, and a program that goes looking
for them reads addresses where nothing answers, which may well stop the machine. But the
firmware knows, and hands over a device tree, a few kilobytes that describe the board.
This library reads it: who is the console, which memory is free, where are the
registers of the device that my driver is for. It needs no heap and no operating system,
so it can be the first thing that an image does.

## A first program

Give it some `.dtb` files, and it says what each board is. `describe_board` could run in
an image as it stands, on the pointer that a boot loader passes.

<!-- example: examples/devicetree_board.cpp -->
```cpp
// Says what a board is, from the device tree that its boot loader left in memory: model,
// processors, console, and the memory that is free. Takes .dtb files, and plays the boot
// loader with each.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <print>
#include <span>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

// `address` is the boot loader's pointer. No tree is larger than 2 MiB, the limit of Linux
// on 64-bit Arm, and that much can be read there. false: it says why there is no board.
bool describe_board(const std::byte* address, dt::memory image) {
  const auto tree = dt::blob::at(address, 2 << 20);
  if (!tree) {
    std::println("  {}", describe(tree.error()));
    return false;
  }
  std::println("  model    {}", tree->root().text("model"));

  std::array<dt::cpu, 16> cpus;
  const auto found = tree->cpus(cpus);
  for (const dt::cpu& cpu : found.listed)
    std::println("  cpu {:<4} {}, {}", cpu.id, cpu.node.text("compatible"), describe(cpu.state));
  if (!found.complete)
    std::println("  and more than this program can use");

  if (const auto console = tree->console())
    if (const auto registers = tree->cpu_reg(console->node, 0))
      std::println("  console  {} at {:#x}", console->node.text("compatible"), registers->address);

  const auto free = tree->usable_memory({{image, tree->where()}});
  if (!free) {
    std::println("  {}", describe(free.error()));
    return false;
  }
  for (const dt::memory piece : *free)
    std::println("  free     {:#x} to {:#x}", piece.address, piece.end());
  return true;
}

int main(int argc, char** argv) {
  if (argc < 2)
    std::println("usage: devicetree_board FILE.dtb...");
  bool good = argc > 1;
  for (const std::filesystem::path path : std::span(argv, argv + argc).subspan(1)) {
    std::vector<char> memory(2 << 20); // the tree, and whatever follows it
    std::ifstream file(path, std::ios::binary);
    file.read(memory.data(), std::ssize(memory));
    std::println("{}", path.filename().string());
    if (file.gcount() == 0) {
      std::println("  cannot be read, or is empty");
      good = false;
    } else if (!describe_board(reinterpret_cast<const std::byte*>(memory.data()),
                               {.address = 0x8'0000, .size = 0x20'0000})) // where the program lies
      good = false;
  }
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
  return good ? 0 : 1;
}
```

Here with the trees that this library is tested on, for two boards and a virtual machine
as QEMU emulates them, and with a file that is no tree:

<!-- output: examples/devicetree_board.out -->
```text
qemu_raspi4b
  model    Raspberry Pi 4 Model B (QEMU raspi4b)
  cpu 0    arm,cortex-a72, can be used
  cpu 1    arm,cortex-a72, can be used
  cpu 2    arm,cortex-a72, can be used
  cpu 3    arm,cortex-a72, can be used
  console  arm,pl011 at 0xfe201000
  free     0x0 to 0x80000
  free     0x280000 to 0x3c000000
qemu_zcu102
  model    ZynqMP ZCU102 (QEMU xlnx-zcu102)
  cpu 0    arm,cortex-a53, can be used
  cpu 1    arm,cortex-a53, can be used
  cpu 2    arm,cortex-a53, can be used
  cpu 3    arm,cortex-a53, can be used
  console  xlnx,zynqmp-uart at 0xff000000
  free     0x0 to 0x80000
  free     0x280000 to 0x80000000
qemu_virt
  model    linux,dummy-virt
  cpu 0    arm,cortex-a76, can be used
  console  arm,pl011 at 0x9000000
  free     0x40000000 to 0x50000000
README.md
  this is not a device tree
```

Try your own: Linux on a Raspberry Pi keeps the tree that it booted with in
`/sys/firmware/fdt`, for root to read. Link `vtr::devicetree`.

`at` checks the whole tree once and returns it, or says what is wrong with it. If you have
the bytes and know how many, `parse(bytes)` does the same. After that you hold nodes,
small values that point into the bytes, so keep the bytes.

- `usable_memory` is the board's memory less what somebody holds: what the tree reserves,
  and the ranges that you name. Name your own image, and the tree for as long as you read
  it; the library cannot know the first. The pieces are to the byte, so round them to
  your pages yourself.
- `cpus` fills your array and says whether it has them all. "Can be used" is said of every
  processor of a Pi, though three of them wait for a start: the tree does not say which
  one is running your program. `cpu.method` and `cpu.release` say how to start the others.
- `for (dt::node node : tree->nodes())` goes through the whole tree, and
  `node.children()` through what is directly below a node. `node.name()` is the name with
  the address behind it, `serial@7e201000`.
- `node.text("model")` is a property as a text, or empty. For the rest there is
  `node.find("reg")`, which gives the property if the node has it. The tree does not
  record what kind of value that is, so you read it as what you know it to be: `cell(i)`,
  the 32-bit number at place `i`; `number(i, 2)`, the 64-bit one that takes the two places
  from `i` on; `has_string("arm,pl011")`, whether a list of texts has this one. A number
  read as a text is not noticed.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find what your driver needs

A driver is for a device, named in `compatible`, and needs its registers, its interrupt
and its clock. In the tree each of those is a riddle: the address is as the device's bus
counts, the interrupt is some numbers for a controller named elsewhere, the clock is a
reference to another node. One call answers each.

<!-- example: examples/devicetree_driver.cpp#driver -->
```cpp
struct uart {
  dt::node node;
  std::uint64_t registers;       // where the CPU finds them
  dt::blob::specifier interrupt; // the controller, and its own numbers for the line
  std::uint64_t clock_hz;
};

// The first PL011 of the board that says all that the driver needs.
std::optional<uart> find_uart(const dt::blob& tree) {
  for (const dt::node port : tree.compatible("arm,pl011")) {
    const auto registers = tree.cpu_reg(port, 0);
    const auto interrupt = tree.interrupt(port, 0);
    const auto clock = tree.clock_rate(port, 0);
    if (registers && interrupt && clock)
      return uart{port, registers->address, *interrupt, *clock};
  }
  return std::nullopt;
}
```

`compatible` leaves out a device that is not in use, as `nodes` and `children` do. If a
device that you know is there does not come, ask `tree.compatible("arm,pl031",
dt::every)`: firmware marks a device `disabled` when it keeps it for itself, as UEFI does
with the clock of QEMU's virtual machine.

The numbers of an interrupt mean what its controller's binding says; for a GIC they are
the kind, the line and the trigger. A device with several takes `interrupt(node, 1)` and
so on, and `cpu_reg` and `clock_rate` count the same way; `cpu_reg` gives the size of the
registers with their address.

Mind the clock. `clock_rate` knows a clock of one fixed rate, and what divides, multiplies
or switches such a clock in a fixed way. A clock controller sets its rates at run time,
and the tree does not know them, so for a device behind one there is no answer, and this
`find_uart` finds nothing. The trees that Linux uses for a Raspberry Pi are of that kind,
unlike QEMU's here. There, `tree.clock(node, 0)` names the controller and the number of
the clock in it: ask the controller's driver, or the firmware.

`interrupt` reads both properties that a device may have for it, `interrupts-extended` and
`interrupts`, and gives the controller itself where a bus in between only passes lines on.
A PCI slot is not in the tree, so its line has a call of its own, `map_interrupt`.

<!-- example: examples/devicetree_driver.cpp#show -->
```cpp
void show(const dt::blob& tree) {
  std::println("{}", tree.root().text("model"));
  const auto port = find_uart(tree);
  if (!port) {
    std::println("  no PL011 here");
    return;
  }
  std::println("  registers at {:#x} (its bus says {:#x})", port->registers,
               port->node.reg(0)->address);

  std::print("  interrupt");
  for (const auto cell : std::span(port->interrupt.cells).first(port->interrupt.count))
    std::print(" {}", cell);
  std::println(" of {}", port->interrupt.provider.text("compatible"));

  std::println("  clock {} Hz", port->clock_hz);

  for (const std::uint64_t buffer : {0x0010'0000, 0x3fff'f000})
    if (const auto bus = tree.dma_address(port->node, buffer, 0x2000))
      std::println("  8 KiB at {:#x}: DMA uses {:#x}", buffer, *bus);
    else
      std::println("  8 KiB at {:#x}: out of reach for DMA", buffer);
}
```

<!-- output: examples/devicetree_driver.out -->
```text
Raspberry Pi 3 Model B (QEMU raspi3b)
  registers at 0x3f201000 (its bus says 0x7e201000)
  interrupt 2 25 of brcm,bcm2836-armctrl-ic
  clock 48000000 Hz
  8 KiB at 0x100000: DMA uses 0xc0100000
  8 KiB at 0x3ffff000: out of reach for DMA
Raspberry Pi 4 Model B (QEMU raspi4b)
  registers at 0xfe201000 (its bus says 0x7e201000)
  interrupt 0 121 4 of arm,gic-400
  clock 48000000 Hz
  8 KiB at 0x100000: DMA uses 0xc0100000
  8 KiB at 0x3ffff000: out of reach for DMA
linux,dummy-virt
  registers at 0x9000000 (its bus says 0x9000000)
  interrupt 0 1 4 of arm,cortex-a15-gic
  clock 24000000 Hz
  8 KiB at 0x100000: DMA uses 0x100000
  8 KiB at 0x3ffff000: DMA uses 0x3ffff000
ZynqMP ZCU102 (QEMU xlnx-zcu102)
  no PL011 here
```

Look at the addresses. A Pi's tree says `0x7e201000` for its serial port, but that is what
the bus calls it; the processor finds it at `0x3f201000` or `0xfe201000`. `node.reg(i)`
gives the bus's number, `cpu_reg(node, i)` the one that you can use. For a DMA engine it
is the other way around, and there may be memory that it cannot reach at all, or only a
part of a buffer: `dma_address(node, address, size)` gives what the device at `node` has
to put on its bus, if that is so for the whole buffer. (That the memory exists is a
question for `memory()`.)

## Read it in an image, before there is a heap

A boot loader passes a pointer. How long the tree is, it says itself, and `at` believes it
only up to the limit that you give: the bytes that you know can be read there.

<!-- example: examples/devicetree_image.cpp#image -->
```cpp
namespace dt = vtr::devicetree;

// The tree at `address`, which an arm64 boot loader passes in register x0, if it is one.
std::optional<dt::blob> tree_at(const std::byte* address) {
  const auto tree = dt::blob::at(address, 2 << 20); // 2 MiB are mapped there
  return tree ? std::optional(*tree) : std::nullopt;
}

// The first bank of memory that the board has.
std::optional<dt::reg_entry> first_memory(const dt::blob& tree) {
  for (const dt::memory bank : tree.memory())
    return dt::reg_entry{bank.address, bank.size};
  return std::nullopt;
}
```

A test boots this in a 64-bit Arm image on QEMU, with the tree that QEMU passes; the image
has the MMU on by then. As long as it is off, a load that is not aligned faults, and the
compiler makes such loads unless you build with `-mstrict-align`. And leave the first
stack some room: a question that climbs the tree, `cpu_reg` for one, takes 2 KiB and more
of it, and `usable_memory` more than 3 KiB; `usable_memory<16>`, for boards with at most
16 pieces of free memory, takes less.

Lookups walk the tree from its start, some more than once. That is fine at boot; keep the
answers, not the questions.

## When it goes wrong

A question that the tree does not answer gives an empty `std::optional`, and does not say
why: the property is not there, or too short, or a bus on the way does not lead to the
CPU, as for a sensor on I2C, whose `reg` is no address that a processor can read. Where
the difference matters, look for the property too: a node with `interrupts` and no answer
from `interrupt` has a line that could not be traced, and one with `clocks` and no answer
from `clock_rate` has a clock whose rate the tree does not say.

`usable_memory` would rather give no answer than a wrong one. If a reservation cannot be
read, or the free memory is in more pieces than there is room for, it returns the reason:
the memory of a tree that you have not understood is not free.

`parse` refuses a tree whose form is damaged, and `describe` says why. What it accepts can
still hold nonsense, but you can ask it anything: the answers come from inside the tree's
bytes. To try that, cut a Pi 4's tree short at every length, then make each of its bytes
wrong in turn, and ask whatever `parse` lets through:

<!-- example: examples/devicetree_damaged.cpp#damage -->
```cpp
tally cut;
for (std::size_t size = 0; size < bytes.size(); ++size)
  cut.take(std::as_bytes(std::span(bytes).first(size)));
print("cut short", cut);

tally wrong;
for (char& byte : bytes) {
  byte = static_cast<char>(~byte);
  wrong.take(std::as_bytes(std::span(bytes)));
  byte = static_cast<char>(~byte);
}
print("one byte wrong", wrong);
```

`take` is where the questions are asked:

<!-- example: examples/devicetree_damaged.cpp#read -->
```cpp
struct tally {
  int read = 0;
  std::map<std::string_view, int> refused;

  void take(std::span<const std::byte> bytes) {
    const auto tree = dt::blob::parse(bytes);
    if (!tree) {
      ++refused[dt::describe(tree.error())];
      return;
    }
    tree->each_node([&](const dt::node& node) { // ask all there is to ask
      node.each_property([](const dt::property& p) { return p.string() || p.cell(0) || true; });
      (void)tree->cpu_reg(node, 0);
      (void)tree->interrupt(node, 0);
      (void)tree->clock_rate(node, 0);
      return true;
    });
    ++read;
  }
};
```

<!-- output: examples/devicetree_damaged.out -->
```text
cut short: 0 read
  3091 refused, the device tree ends too early
one byte wrong: 1831 read
     4 refused, a version of the device tree format that this program cannot read
     4 refused, the device tree ends too early
   279 refused, the device tree is damaged: a name in it has no end
     1 refused, the device tree is damaged: a node in it has no beginning or no end
    35 refused, the device tree is damaged: a part of it lies outside the whole
   933 refused, the device tree is damaged: neither a node nor a property where one must be
     4 refused, this is not a device tree
```

Most of the 1831 that were read have a wrong letter or number in them somewhere, and
nothing in the format could tell. An address out of a tree is the firmware's word and no
more.

## Testing your program

The tree is bytes, so a test reads a file. QEMU writes the tree of its virtual machine
with `-machine virt,dumpdtb=virt.dtb`, and `dtc` from the device tree compiler's package
makes one from a source text that you write. Put your board detection behind a function
that takes a `blob`, as `find_uart` does, and test it on your PC against every board that
you have a tree of, with no board on the desk.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for finding your way on a board. Images in this repository boot by its older
calls on QEMU's Raspberry Pi 3 and 4, ZCU102 and virtual machine. `usable_memory`, `cpus`
and `console` have read the trees of those machines in tests, and no image starts by them
yet. The library reads a tree and does not change one: an overlay has to be applied before.
