# devicetree: ask the board what it is

One image is to run on a Raspberry Pi 3, a Pi 4 and an emulator. Their serial ports sit at
three addresses, on two kinds of interrupt controller, and a program that goes looking
for them reads addresses where nothing answers, which may well stop the machine. But the
firmware knows, and hands over a device tree, a few kilobytes that describe the board.
This library reads it: who is the console, how much memory is there, where are the
registers of the device that my driver is for. It needs no heap and no operating system,
so it can be the first thing that an image does.

## A first program

Give it some `.dtb` files, and it says what each board is.

<!-- example: examples/devicetree_board.cpp -->
```cpp
// Says what a board is, from the device tree that its firmware hands over: model, memory,
// processors and console, for each .dtb file named on the command line.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <print>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

// The first string of a property, or "?".
std::string_view text(const dt::node& node, std::string_view name) {
  const auto property = node.find(name);
  return property ? property->string().value_or("?") : "?";
}

void describe_board(const dt::blob& tree) {
  std::println("  model    {}", text(tree.root(), "model"));

  std::uint64_t memory = 0;
  std::map<std::string_view, int> cpus; // how many of each kind
  tree.each_node([&](const dt::node& node) {
    if (text(node, "device_type") == "memory")
      for (std::size_t i = 0; const auto bank = node.reg(i); ++i)
        memory += bank->size;
    if (text(node, "device_type") == "cpu")
      ++cpus[text(node, "compatible")];
    return true; // go on to the next node
  });
  std::println("  memory   {} MiB", memory >> 20);
  for (const auto& [core, count] : cpus)
    std::println("  cpus     {} x {}", count, core);

  if (const auto chosen = tree.find_path("/chosen"))
    if (const auto console = tree.resolve(text(*chosen, "stdout-path")))
      if (const auto registers = tree.cpu_reg(*console, 0))
        std::println("  console  {} at {:#x}", text(*console, "compatible"), registers->address);
}

int main(int argc, char** argv) {
  for (const std::filesystem::path path : std::span(argv, argv + argc).subspan(1)) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
    std::println("{}", path.filename().string());
    if (!file) {
      std::println("  cannot be read");
      continue;
    }

    const auto tree = dt::blob::parse(std::as_bytes(std::span(bytes)));
    if (tree)
      describe_board(*tree);
    else
      std::println("  {}", dt::describe(tree.error()));
  }
}
```

Here with the trees that this library is tested on, for two boards and a virtual machine
as QEMU emulates them, and with a file that is no tree:

<!-- output: examples/devicetree_board.out -->
```text
qemu_raspi4b
  model    Raspberry Pi 4 Model B (QEMU raspi4b)
  memory   960 MiB
  cpus     4 x arm,cortex-a72
  console  arm,pl011 at 0xfe201000
qemu_zcu102
  model    ZynqMP ZCU102 (QEMU xlnx-zcu102)
  memory   2048 MiB
  cpus     4 x arm,cortex-a53
  console  xlnx,zynqmp-uart at 0xff000000
qemu_virt
  model    linux,dummy-virt
  memory   256 MiB
  cpus     1 x arm,cortex-a76
  console  arm,pl011 at 0x9000000
README.md
  this is not a device tree
```

Try your own: Linux on a Raspberry Pi keeps the tree that it booted with in
`/sys/firmware/fdt`, for root to read. Link `vtr::devicetree`.

`parse` checks the whole tree once and returns it, or says what is wrong with it. After
that you hold nodes, small values that point into the bytes, so keep the bytes.

- `node.name()` is the name with the address behind it, `serial@7e201000`, and `each_node`
  goes through the nodes in the order of the tree.
- `node.find("model")` gives a property if the node has it. The tree does not record what
  kind of value that is, so you read it as what you know it to be: `string()`, the first
  text of a list too; `cell(i)`, the 32-bit number at place `i`; `number(i, 2)`, the
  64-bit one that takes the two places from `i` on. Each is empty if the property is too
  short for it, or has no end of a text; a number read as a text is not noticed.
- `property->has_string("arm,pl011")` looks through a list of texts.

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

// The first PL011 of the board that is in use and says all that the driver needs.
std::optional<uart> find_uart(const dt::blob& tree) {
  std::optional<uart> found;
  tree.each_compatible("arm,pl011", [&](const dt::node& node) {
    const auto status = text(node, "status");
    if (status != "?" && status != "okay" && status != "ok")
      return true; // disabled, or kept for somebody else: look at the next one
    const auto registers = tree.cpu_reg(node, 0);
    const auto interrupt = tree.interrupt(node, 0);
    const auto clock = tree.clock_rate(node, 0);
    if (registers && interrupt && clock)
      found = uart{node, registers->address, *interrupt, *clock};
    return !found;
  });
  return found;
}
```

`text` is the function from the first program. The numbers of an interrupt mean what its
controller's binding says; for a GIC they are the kind, the line and the trigger. A device
with several takes `interrupt(node, 1)` and so on, and `cpu_reg` and `clock_rate` count
the same way; `cpu_reg` gives the size of the registers with their address.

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
  std::println("{}", text(tree.root(), "model"));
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
  std::println(" of {}", text(port->interrupt.provider, "compatible"));

  std::println("  clock {} Hz", port->clock_hz);

  for (const std::uint64_t buffer : {0x0010'0000, 0x5000'0000})
    if (const auto bus = tree.dma_address(port->node, buffer))
      std::println("  memory at {:#x}: DMA uses {:#x}", buffer, *bus);
    else
      std::println("  memory at {:#x}: out of reach for DMA", buffer);
}
```

<!-- output: examples/devicetree_driver.out -->
```text
Raspberry Pi 3 Model B (QEMU raspi3b)
  registers at 0x3f201000 (its bus says 0x7e201000)
  interrupt 2 25 of brcm,bcm2836-armctrl-ic
  clock 48000000 Hz
  memory at 0x100000: DMA uses 0xc0100000
  memory at 0x50000000: out of reach for DMA
Raspberry Pi 4 Model B (QEMU raspi4b)
  registers at 0xfe201000 (its bus says 0x7e201000)
  interrupt 0 121 4 of arm,gic-400
  clock 48000000 Hz
  memory at 0x100000: DMA uses 0xc0100000
  memory at 0x50000000: out of reach for DMA
linux,dummy-virt
  registers at 0x9000000 (its bus says 0x9000000)
  interrupt 0 1 4 of arm,cortex-a15-gic
  clock 24000000 Hz
  memory at 0x100000: DMA uses 0x100000
  memory at 0x50000000: DMA uses 0x50000000
ZynqMP ZCU102 (QEMU xlnx-zcu102)
  no PL011 here
```

Look at the addresses. A Pi's tree says `0x7e201000` for its serial port, but that is what
the bus calls it; the processor finds it at `0x3f201000` or `0xfe201000`. `node.reg(i)`
gives the bus's number, `cpu_reg(node, i)` the one that you can use. For a DMA engine it
is the other way around, and there may be memory that it cannot reach at all:
`dma_address(node, address)` gives what the device at `node` has to put on its bus. It
answers for one byte, so ask for the last byte of a buffer too, and see that the two
answers are as far apart as the bytes are. (That the memory exists is a question for the
memory nodes.)

## Read it in an image, before there is a heap

A boot loader passes a pointer. How long the tree is, it says itself.

<!-- example: examples/devicetree_image.cpp#image -->
```cpp
namespace dt = vtr::devicetree;

// The tree at `address`, which an arm64 boot loader passes in register x0.
std::optional<dt::blob> tree_at(const std::byte* address) {
  if (!address || reinterpret_cast<std::uintptr_t>(address) % 8 != 0)
    return std::nullopt;  // the loader has passed none
  std::uint32_t size = 0; // the second word of the tree, its high byte first
  for (int i = 4; i < 8; ++i)
    size = size << 8 | std::to_integer<std::uint32_t>(address[i]);
  if (size > 2u << 20)
    return std::nullopt; // larger than any real one, so this is no tree
  const auto tree = dt::blob::parse({address, size});
  return tree ? std::optional(*tree) : std::nullopt;
}

// The first bank of memory that the board has.
std::optional<dt::reg_entry> first_memory(const dt::blob& tree) {
  std::optional<dt::reg_entry> bank;
  tree.each_node([&](const dt::node& node) {
    const auto type = node.find("device_type");
    if (type && type->string() == "memory")
      bank = node.reg(0);
    return !bank;
  });
  return bank;
}
```

A test boots this in a 64-bit Arm image on QEMU, with the tree that QEMU passes; the image
has the MMU on by then. As long as it is off, a load that is not aligned faults, and the
compiler makes such loads unless you build with `-mstrict-align`. And leave the first
stack some room: a question that climbs the tree, `cpu_reg` for one, takes 2 KiB and more
of it. Not all of a bank is yours: your image is in it, and so may be the tree. Leave out
what `tree.reservation(i)` lists, and the `reg` of each child of `/reserved-memory`.

Lookups walk the tree from its start, some more than once. That is fine at boot; keep the
answers, not the questions.

## When it goes wrong

A question that the tree does not answer gives an empty `std::optional`, and does not say
why: the property is not there, or too short, or a bus on the way does not lead to the
CPU, as for a sensor on I2C, whose `reg` is no address that a processor can read. Where
the difference matters, look for the property too: a node with `interrupts` and no answer
from `interrupt` has a line that could not be traced, and one with `clocks` and no answer
from `clock_rate` has a clock whose rate the tree does not say.

The functions that you give to `each_node` and the other walks must not throw: the walk is
`noexcept`, so the program ends there, whatever you catch around it. Collect in a walk,
and do what can fail after it.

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

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for finding your way on a board; images in this repository boot by it on
QEMU's Raspberry Pi 3 and 4, ZCU102 and virtual machine. It answers hard questions well
and makes the easy ones long.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `return property ? property->string().value_or("?") : "?";` breaks 1: each program
  writes this helper, because a property may be missing and may not be text. Wanted:
  `node.text("model")`.
- `if (text(node, "device_type") == "memory")` breaks 4: the memory, the processors and
  the console are what everyone asks first. Wanted:
  `for (auto bank : tree.memory())`, `tree.cpus()` and `tree.console()`.
- `if (status != "?" && status != "okay" && status != "ok")` breaks 4: `each_compatible`
  also gives the devices that the board does not use, and the test for it has three
  parts. Wanted: devices in use only, unless asked.
- `if (const auto bus = tree.dma_address(port->node, buffer))` breaks 4: a buffer has a
  length, and part of it can be out of reach. Wanted:
  `tree.dma_address(node, address, size)`.
- `return true; // go on to the next node` breaks 2: a walk goes through a function whose
  result says whether to go on, and which must not throw. Wanted:
  `for (dt::node node : tree.nodes())`.
- `size = size << 8 | std::to_integer<std::uint32_t>(address[i]);` breaks 1: every image
  takes the length out of the header by hand. Wanted: `dt::blob::at(address, limit)`.
- "a caller leaves the reserved regions out itself" breaks 4: free memory is what an image
  asks for next, and it takes two lists and a subtraction. Wanted: `tree.usable_memory()`.
- Holds 5: an interrupt or a clock's rate that the tree does not say is no answer, and
  never a number that looks like one.
