# The target programs of 12m batch 9

Written before the library code, for decision 0250. None of them has been compiled. Each
becomes its library's example, and this file goes when the last one has. Where a program
and the record differ in the end, the record says why.

What a program prints is written by hand here too, and is the claim that its test holds.

## machine: `machine_target.cpp`

A disk that answers, one that is out of reach, and one that does not answer in time. The
question that the program must settle is who has the buffer after the third.

```cpp
// A disk driver on a board where the disk does not see the processor's cache, and what
// becomes of a buffer when the disk does not answer.
#include <cstring>
#include <expected>
#include <print>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/cached_memory.hpp>
#include <vtr/machine/transfers.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace machine = vtr::machine;
using ram = machine::testing::cached_memory<8192>; // the processor sees it through its cache

// The disk's side of the cable: it writes a sector to memory, now or much later.
struct disk {
  void read(vtr::dma_addr to) {
    target = to;
    if (!slow)
      finish();
  }
  void finish() { // it writes past the cache, as a real one does
    if (running)
      std::memcpy(ram::seen_by_device(target, 512).data(), "sector 7", 8);
    done = running;
  }
  void reset() { running = false, done = false; } // from here on it writes nothing
  vtr::dma_addr target{};
  bool slow = false, running = true, done = false;
};

// The driver.
template <machine::dma_domain Memory>
class disk_driver {
public:
  disk_driver(disk& device, Memory& memory) : disk_(device), transfers_(memory) {}
  ~disk_driver() { stop(); } // before the buffers go

  std::expected<vtr::lease, const char*> read_sector(vtr::lease buffer) {
    auto transfer = transfers_.device_writes(buffer);
    if (!transfer)
      return std::unexpected(describe(transfer.error()));
    transfer->give([&](vtr::dma_addr to) { disk_.read(to); });
    if (!disk_.done) // a real driver waits here, and only so long
      return std::unexpected("the disk does not answer");
    return transfer->received(512);
  }

  // The disk writes nothing after its reset: now the buffers that it had can go back.
  void stop() {
    disk_.reset();
    transfers_.device_stopped();
  }
  std::size_t held_back() const { return transfers_.held_back(); }

private:
  disk& disk_;
  machine::transfers<Memory, ram::order, 4> transfers_; // at most four at a time
};

int main() {
  vtr::buffer_pool pool(ram::bytes(), 512, 2);
  // The disk calls the first 4 KiB of the memory 0xc0000000.
  machine::linear_dma_domain<ram> memory({ram::start, vtr::dma_addr{0xc000'0000}, 4096});
  disk device;
  disk_driver driver(device, memory);

  const auto try_it = [&](const char* what) {
    const auto sector = driver.read_sector(pool.try_acquire());
    std::string_view text = sector ? std::string_view(reinterpret_cast<const char*>(
                                         sector->bytes().data()), 8)
                                   : sector.error();
    std::println("{}: {}; {} with the disk", what, text, driver.held_back());
  };
  try_it("a good disk");

  device.slow = true;
  try_it("a slow disk");
  std::println("the pool has {} of 2", pool.available());
  auto other = pool.try_acquire(); // somebody else's work goes on
  std::memcpy(other.append(8).data(), "my notes", 8);
  device.finish(); // too late, and into the buffer that nobody else has
  std::println("the other buffer: {}", std::string_view(reinterpret_cast<const char*>(
                                           other.bytes().data()), 8));

  driver.stop();
  std::println("after a reset: {} with the disk, the pool has {} of 2", driver.held_back(),
               pool.available());
}
```

```text
a good disk: sector 7; 0 with the disk
a slow disk: the disk does not answer; 1 with the disk
the pool has 1 of 2
the other buffer: my notes
after a reset: 0 with the disk, the pool has 1 of 2
```

(One of the two is `other`'s at the end.)

## regs: `regs_target.cpp`

```cpp
// Says hello on the serial port of a Raspberry Pi Pico 2, on a simulated one.
#include <chrono>
#include <cstdint>
#include <deque>
#include <print>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/regs/wait.hpp>

using namespace vtr::regs;
using namespace std::chrono_literals;

// What a sender needs of the RP2350's UART: offsets, widths and bits from the data sheet.
struct data : reg<0x00, std::uint32_t, access::wo> {}; // a read would take a received byte
struct flags : reg<0x18, std::uint32_t, access::ro> {
  static constexpr bit<5> fifo_full{};
};

// The driver. False when the port takes no byte for 5 ms: at 9600 baud one leaves in 1 ms.
bool send(auto& uart, std::string_view text, auto& clock) {
  for (const unsigned char c : text) {
    if (!wait_until(uart, flags::fifo_full, false, 5ms, clock))
      return false;
    uart.write(data{}, c);
  }
  return true;
}

// The bench: a chip with these two registers, and the 32 bytes that wait in it.
int main() {
  std::deque<char> fifo;
  bool cable = true;
  sim_space<2> chip;
  chip.add(flags{}, on_read([&] {
             if (cable && !fifo.empty()) { // a byte leaves
               std::print("{}", fifo.front());
               fifo.pop_front();
             }
             return flags::fifo_full(fifo.size() == 32);
           }));
  chip.add(data{}, on_write([&](std::uint32_t c) { fifo.push_back(static_cast<char>(c)); }));
  block uart(chip.bus());
  std::chrono::steady_clock clock;

  send(uart, "Hello from a Pico 2 that is still in the post.\n", clock);
  while (!fifo.empty())
    (void)uart.get(flags::fifo_full);

  cable = false; // nothing takes a byte out
  if (!send(uart, "Is there anybody at the other end of this cable?\n", clock))
    std::println("the port is stuck");
}
```

```text
Hello from a Pico 2 that is still in the post.
the port is stuck
```

Each lambda captures one or two references: two pointers' worth (item 9).

## topology: `topology_target.cpp`

```cpp
// Places a server's workers: one to a core, in groups that share a cache; and on a machine
// with two sockets, a core of its own on each for the thread that must answer fast.
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

void print(const topo::cpu_set& cpus) {
  for (const unsigned id : cpus)
    std::print(" {}", id);
  std::println("");
}

void place_workers(const topo::machine& pc) {
  for (const topo::cpu_group group : pc.groups(pc.one_per_core(), 3)) {
    if (group.cache)
      std::print("  {} MiB of cache for the workers on", group.cache->size >> 20);
    else
      std::print("  no level 3 cache is known for the workers on");
    print(group.cpus);
  }
}

void share_out(const topo::machine& m) {
  for (unsigned node = 0; node < m.node_count; ++node) {
    const topo::cpu_set ours = m.node_cpus(node) & m.usable();
    if (ours.empty())
      continue; // nothing on this node is ours
    const unsigned fast = ours.first();
    std::print("  node {}: {} answers fast, work on", node, fast);
    print(ours - m.smt_siblings(fast)); // none, if the node has only that core
  }
}

int main() {
  // A desktop with 16 cores of two threads, where each half of the cores has its own cache.
  topo::machine pc = topo::machine::uniform({.packages = 1, .cores = 16, .threads = 2});
  for (const auto* cpus : {"0-7,16-23", "8-15,24-31"})
    pc.add_cache({.level = 3, .size = 32 << 20, .shared = *topo::parse_cpu_list(cpus)});
  std::println("a desktop:");
  place_workers(pc);

  pc.allowed = *topo::parse_cpu_list("6-9,20-23");
  std::println("in a container that has processors 6-9 and 20-23:");
  place_workers(pc);

  std::println("a small board, of which only the number is known:");
  place_workers(topo::machine::uniform({.packages = 1, .cores = 4, .threads = 1}));

  std::println("a server with two sockets:");
  share_out(topo::machine::uniform({.packages = 2, .cores = 4, .threads = 2}));
}
```

```text
a desktop:
  32 MiB of cache for the workers on 0 1 2 3 4 5 6 7
  32 MiB of cache for the workers on 8 9 10 11 12 13 14 15
in a container that has processors 6-9 and 20-23:
  32 MiB of cache for the workers on 6 7 20 21
  32 MiB of cache for the workers on 8 9
a small board, of which only the number is known:
  no level 3 cache is known for the workers on 0 1 2 3
a server with two sockets:
  node 0: 0 answers fast, work on 1 2 3 9 10 11
  node 1: 4 answers fast, work on 5 6 7 13 14 15
```

`uniform` numbers as Linux does on a PC: first one thread of every core, then the second
threads. It gives each package a memory node of its own.

## devicetree: `devicetree_target.cpp`

```cpp
// Says what a board is, from the device tree that its boot loader left in memory: model,
// processors, console, and the memory that is free.
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <print>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>

namespace dt = vtr::devicetree;

// `address` is the boot loader's pointer. No tree is larger than 2 MiB (the limit of Linux on
// AArch64), and that much is mapped behind it.
int describe_board(const std::byte* address, dt::memory image) {
  const auto tree = dt::blob::at(address, 2 << 20);
  if (!tree) {
    std::println("{}", describe(tree.error()));
    return 1;
  }
  std::println("model    {}", tree->root().text("model"));

  std::array<dt::cpu, 16> cpus;
  const auto found = tree->cpus(cpus);
  for (const dt::cpu& cpu : found.listed)
    std::println("cpu {:3}  {}, {}", cpu.id, cpu.node.text("compatible"), describe(cpu.state));
  if (!found.complete)
    std::println("and more than this program can use");

  if (const auto console = tree->console())
    if (const auto registers = tree->cpu_reg(console->node, 0))
      std::println("console  {} at {:#x}", console->node.text("compatible"), registers->address);

  const auto free = tree->usable_memory({{image, tree->where()}});
  if (!free) {
    std::println("{}", describe(free.error()));
    return 1;
  }
  for (const dt::memory piece : *free)
    std::println("free     {:#x} to {:#x}", piece.address, piece.end());
  return 0;
}

int main(int argc, char** argv) {
  if (argc < 2)
    return 2;
  std::vector<char> memory(2 << 20); // as the boot loader has it: the tree, and what follows
  std::ifstream(argv[1], std::ios::binary).read(memory.data(), std::ssize(memory));
  return describe_board(reinterpret_cast<const std::byte*>(memory.data()),
                        {.address = 0x8'0000, .size = 0x20'0000}); // where the program lies
}
```

What it prints for `qemu_raspi4b` is not written here: the reservations of that tree are
to be read from the tree, by hand, and compared.

`where()` is the tree's own place, as an address of the machine. In this program it is an
address of the PC, which is no memory of the board: it takes nothing away.

## acpi: `acpi_target.cpp`

```cpp
// Says what a PC is made of, from the tables that its firmware left in memory. The memory is
// a copy, saved from a running machine: each piece of it is an address and a file.
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <print>
#include <span>
#include <string>
#include <vector>
#include <vtr/acpi/acpi.hpp>

namespace acpi = vtr::acpi;

int main(int argc, char** argv) {
  std::map<std::uint64_t, std::vector<char>> memory;
  for (int i = 1; i + 1 < argc; i += 2) {
    std::ifstream file(argv[i + 1], std::ios::binary);
    memory[std::stoull(argv[i], nullptr, 16)].assign(std::istreambuf_iterator<char>(file), {});
  }

  // Where the program finds `size` bytes of the machine's memory; null if they were not saved.
  acpi::basic_tables pc([&](std::uint64_t address, std::size_t size) -> const std::byte* {
    auto piece = memory.upper_bound(address);
    if (piece == memory.begin())
      return nullptr;
    --piece;
    const auto bytes = std::as_bytes(std::span(piece->second));
    const std::uint64_t at = address - piece->first;
    return at <= bytes.size() && size <= bytes.size() - at ? &bytes[at] : nullptr;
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
    std::print("node {}: {} KiB at {:#x}, processors", piece.node, piece.size >> 10,
               piece.address);
    for (const acpi::processor cpu : pc.processor_nodes())
      if (cpu.node == piece.node)
        std::print(" {}", cpu.id);
    std::println("");
  }

  if (const auto input = pc.interrupt_input(4))
    std::println("the first serial port: input {} of the I/O APIC at {:#x}, {}", input->pin,
                 input->io_apic, input->level ? "level" : "edge");
}
```

```text
FACP: ... (the tables of `q35-tables.bin`, by name)
node 0: 640 KiB at 0x0, processors 0 1 2 3
node 0: 130048 KiB at 0x100000, processors 0 1 2 3
node 1: 131072 KiB at 0x8000000, processors 4 5
the first serial port: input 4 of the I/O APIC at 0xfec00000, edge
```

## pci: `pci_target.cpp`

Against `pci::host` as it is on `driver-apis`.

```cpp
// A board whose firmware has not touched PCI: numbers the buses, gives each device its
// addresses, starts the disk, and starts it again after a reset. The board is simulated.
#include <array>
#include <cstdint>
#include <print>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>

namespace pci = vtr::pci;
using board = pci::testing::sim_config<4>;

// A slot, and an NVMe disk in it.
void build(board& b) {
  const auto slot = b.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  b.pcie(slot, pci::port_type::root_port);
  const auto disk = b.add(slot, 0, 0, 0x1b36, 0x0010, 0x010802);
  b.bar(disk, 0, 0x4000, pci::testing::bar_kind::mem64);
  b.msix(disk, 65, 0, 0x2000, 0, 0x3000);
  b.pcie(disk, pci::port_type::endpoint);
}

// Its registers are mapped, its interrupt 0 goes to `line`, and it may use memory.
auto start_disk(auto& pc, pci::address place, vtr::dma_addr line) {
  auto registers = pc.open(place, {.bar = 0, .least = 0x1000});
  std::println("  interrupts by {}", describe(pc.send_interrupts(place, line, 48)));
  registers.start_dma();
  return registers;
}

int main() {
  board b;
  build(b);
  // The processor sees 256 MiB of PCI memory at 0x600000000; on the bus it is at 0xc0000000.
  pci::host_bridge bridge;
  bridge.add({vtr::bus_addr{0xc000'0000}, vtr::phys_addr{0x6'0000'0000}, 256u << 20});

  std::array<pci::node, 16> room;
  pci::topology_view found(room);
  if (!pci::assign(b, pci::resources_of(bridge, 0, 255), found).complete())
    return 1;

  pci::testing::sim_registers registers(b); // stands for what the BARs lead to
  pci::host pc(b.access(), bridge, registers.map(), registers.dma());
  for (const pci::address place : pc.all(pci::any)) {
    const pci::device device = pc.function(place);
    std::print("{}: {}", place, describe(device.kind()));
    if (const auto below = device.bridge())
      std::print(" to bus {}", below->secondary);
    if (const auto msix = device.msix())
      std::print(", {} interrupts", msix->count);
    std::println("");
  }

  const auto place = pc.first(pci::kind::nvme);
  if (!place)
    return 1;
  auto disk = start_disk(pc, *place, vtr::dma_addr{0xfee0'0000});

  // It hangs. The port resets it, and it is as it was before the driver came.
  disk.stop_dma();
  std::array<pci::saved_function, 4> storage;
  const auto reset = pci::reset_below(pc, *place, storage, b.clock());
  std::println("after {} ms: {}", reset.took_us / 1000, describe(reset.state));
  if (reset.state == pci::reset_state::done)
    disk = start_disk(pc, *place, vtr::dma_addr{0xfee0'0000});
}
```

```text
00:01.0: PCI bridge to bus 1
01:00.0: NVMe disk, 65 interrupts
  interrupts by MSI-X
after 102 ms: it answers
  interrupts by MSI-X
```

The driver programs its interrupt again, so this program needs no saved MSI-X table. That
is a reason to leave the mapper out of `reset_below`: item 35 is settled when `pci` is
built.
