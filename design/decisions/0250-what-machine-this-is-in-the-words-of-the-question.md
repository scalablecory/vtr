# 0250: What machine this is, in the words of the question

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 9)
- Governs: `libraries/platform/machine/`, `libraries/platform/regs/`,
  `libraries/platform/devicetree/`, `libraries/platform/acpi/`,
  `libraries/platform/pci/`, `libraries/platform/topology/`, `hal/linux/topology-linux/`,
  `hal/barrier/`

## Context

Six header-only libraries say what a machine is and give access to it. Each reads its
table or register correctly and leaves the question to the program: which memory is free,
which processors may be started, which workers share a cache. The guides of 12l each
wrote that part by hand, and so do the platforms:

| by hand | where |
|---|---|
| memory less the reservations, console, processors, "is it in use" | `platforms/aarch64-kernel/include/vtr/platform/board.hpp` |
| the size of a tree from its first eight bytes, three times; processors | `platforms/aarch64-uefi/src/` (`entry.cpp`, `smp.cpp`) |
| every loop over `max_cpus` | `examples/multicore-http/main.cpp`, the guides |
| begin, "characters lost", end of a console's text | the consoles of four HALs |
| map, unmap, and which of the two directions | each driver with DMA |

The copies differ. `aarch64-kernel` skips a disabled device but not a disabled memory
node. `aarch64-uefi` skips neither, and takes a processor that is listed twice as two. It
bounds the size that a tree claims for itself at boot and in `smp.cpp`; its
`rtc_seconds` relies on the check at boot. Those are read from the code; no machine is
known to have such a tree. Converting the platforms is an item of its own, after this
batch.

The wishes are Claude's, from writing the guides (phase 12m, batch 9). The owner has not
asked for them.

Batch 15 (decision record 0246) has built `pci::host`: find a device, `open` its
registers, `send_interrupts`. That is the largest wish for `pci`, and it is not built
twice. It also added `machine::testing::host_dma`.

## Alternatives

- **One object for the machine**, `machine::describe()`, over ACPI or a device tree. It
  would need both readers in every image, and a kernel needs its console long before its
  memory. Rejected.
- **Convert the old calls** (`each_node`, `uart.template get<F>()`, `read_msix`). The
  register calls alone are in 63 headers of `hal/`, and most are claimed by others. The
  old calls stay and mean what they meant; the new ones are beside them.
- **Return vectors.** Short to write, but these libraries run before there is a heap.
  Ranges that look as they go need no memory.
- **A mapping that owns its buffer** and frees it when it ends. This record had it first.
  A driver whose wait runs out returns, and the buffer is in its pool again while the
  disk may still write into it. A sentence in a README does not stop that.
- **`usable_memory` without any memory of its own**, looking through all reservations for
  each piece. This record had it first. It ends, but on a hostile tree only in theory.

## Decision

### For all six

- **1. Additions only.** No existing call changes its meaning, its result or its size;
  items 5 and 6 refuse two mistakes that compiled. An image that uses none of this is the
  same to the byte, checked by a footprint diff on `kvm-x86_64` and `qemu-aarch64` at the
  first build of each library.
- **2. A question about a list is a range** for `for`, forward only, without allocation,
  and it ends at a malformed entry as the old walk does. The iterators point into the
  table: the table outlives them. Going through one takes time in proportion to the
  table's bytes, whatever they say. An answer that must compare entries with each other
  (items 16, 17 and 25) does so in room of a fixed size: without that, a hostile tree of
  16 MiB with some hundred thousand entries costs their square, before there is a
  watchdog.
- **3. What cannot be known is said**, as no value or a count beside the result, never as
  a guess that looks like an answer.

### `regs`

```cpp
struct flags : reg<0x18, std::uint32_t, access::ro> {
  static constexpr bit<5> fifo_full{};
};
struct control : reg<0x20, std::uint32_t, access::rw, w1c<29, 30>, sc<31>> {
  static constexpr bit<0> enable{};
  static constexpr bits<1, 2, speed> rate{};
  static constexpr bit<29> write_error{};
};

if (uart.get(flags::fifo_full)) ...
uart.set(control::enable(true), control::rate(speed::fast)); // one read, one write
uart.clear(control::write_error);
```

- **4. A field is a value** that knows its register, so no call needs `.template`. A
  field takes its access from the register, which names its bits that are not plain
  (`w1c`, `w1s`, `rc`, `sc`). There is no second list to forget. `set` of a flag or of a
  read-only field does not compile, and neither does a field over bits of two kinds.
- **5. `set` with several fields** is one read and one write. It writes flags as "no
  change", as `set` does now. `modify` with its lambda stays, but what the lambda gets no
  longer has `set` for a flag or a read-only field. The five uses in the tree set plain
  fields. A `value` that is built to be written whole can set every field, as before.
  One way around it stays: a lambda that names its parameter's type, `value<control>& c`,
  gets the whole `value`. To refuse that would stop correct old code from compiling. The
  guide shows `set` with several fields, where there is no such way.
- **6. An old field that its register's `fields` does not list**, though its access is
  special, is refused by the compiler where it is used. The tree has three such fields
  outside this library: two in `rp2350`, listed, and `tx_overrun` in `cortex_m`'s UART,
  not listed and not used. So no file of another's changes. Items 5 and 6 are the only
  tightenings of old calls.
- **7. `<vtr/regs/wait.hpp>`**: `wait_until(uart, flags::fifo_full, false, 5ms, clock)`
  spins, for a program that has nothing else to do, and is `[[nodiscard]] bool`. It looks
  once more after the limit, so an interrupt that took the time is not a fault of the
  device. The clock is an argument: a library cannot know the board's.
- **8. Arrays**: `using channels = array<0x100, 0x40, 8>`, then
  `at(dma, channels{}, n).set(control::enable(true))`, where `control`'s offset counts
  from the start of a channel. An `n` past the end panics. It is a header of its own,
  `<vtr/regs/array.hpp>`, because of the panic: `regs` now depends on `core`, and
  `regs.hpp` still includes nothing of it.
- **9. The model's hooks take a lambda** that captures, stored in the slot: up to two
  pointers' worth, and a larger one does not compile. The function pointers stay.

### `topology`

```cpp
for (unsigned id : pc.usable()) ...
const topo::cpu_set work = ours - its_core;
for (const topo::cpu_group group : pc.groups(work, 3)) ... // group.cpus, group.cache
```

- **10. `cpu_set`** can be gone through in order, and has `|`, `-` and their `=` forms.
  `one_per_core()` without a node is for the whole machine.
- **11. `groups(workers, level)`** puts each worker into exactly one group, and a group
  has its processors and its cache. Where two caches claim one worker, the first has it.
  Workers whose cache of that level is not known come last, one group for each memory
  node, with a null `cache`: that they share one is not known, and the group says so. A
  machine that says nothing is then one group, not as many as it has processors.
- **12. `machine::uniform({.packages = 1, .cores = 16, .threads = 2})`** for tests and for
  kernels that know, and **`add_cpu`**, which refuses a double and counts what does not
  fit, as `add_cache` does.
- **13. `cpu_time()` and `node_of_interface("eth0")` are functions of `topology-linux`**,
  not members of `machine` as the wish had them: only a Linux process has a quota or a
  sysfs, and a member would grow every machine. `cpu_time()` gives the smallest quota on
  the way up the cgroup tree (version 1 or 2) in processors (1.5), or nothing without
  one. `node_of_interface` gives the node of a network card, or nothing.

### `devicetree`

```cpp
const auto tree = dt::blob::at(address, 16 << 20); // a boot loader's pointer
for (dt::node port : tree->compatible("arm,pl011")) ...
const auto free = tree->usable_memory(mine); // mine: the image, the tree
if (!free)
  return free.error();
for (dt::memory piece : *free) ...
```

- **14. `blob::at(address, limit)`** reads the header, and refuses a size above `limit`
  before it reads further. What it cannot check is that `limit` bytes are mapped; the
  comment says so. `where()` gives the tree's own place, for item 17.
- **15. Devices in use only.** `nodes()`, `children()` and `compatible(name)` leave out a
  node whose `status` is neither `okay` nor `ok`, with everything below it. The `each_`
  calls give all, as before.
  **`dt::every`** as an argument makes the new calls give all too. The reason is a device
  that the firmware keeps for itself: UEFI on QEMU's `virt` marks the clock (PL031)
  `disabled` because it is the firmware's, and `aarch64-uefi` reads it nevertheless, on
  purpose. A test has that tree: `compatible("arm,pl031")` finds nothing, and with
  `dt::every` it finds the clock. The guide says it in one line, where somebody looks who
  misses a device.
- **16. `cpus(out)` is different**, because the specification is: `disabled` on a
  processor means "not running yet". It fills the caller's list with each processor once,
  by its `reg`, with its `enable-method`, its release address and its state: it can be
  used, it is not running yet, or it is unusable. The tree does not say which one runs the
  program. The answer says whether the list has them all; a processor whose number cannot
  be read is missing from it too. A kernel gives it room for the cores that it can run.
  The cost is one walk, and for each processor node a look through the list.
- **17. `memory()`** gives the pieces of the root's memory nodes in use, as the tree has
  them. **`usable_memory<Room>(also)`** gives them less the header's reservations, the
  children of `/reserved-memory` that have an address, disabled ones too, and the
  caller's own ranges, in the order of their addresses, and no byte twice where two nodes
  overlap. A reservation whose address does not translate is taken as it is written: to
  keep back too much is safe. One that cannot be read at all is a reason,
  `bad_reservation`.
  It holds at most `Room` pieces and `Room` windows of `/reserved-memory` (64 unless told
  otherwise). A reservation is taken away when it is read and not held, so their number
  has no limit. A tree that needs more room gets no answer but a reason, `too_many`: a
  reservation that is left out would be memory given away. So it always ends: one walk
  over the tree, and for each entry a look through at most `Room` others. A test gives it
  16 MiB of reservations and counts the steps. The two reasons are a type of their own,
  `memory_error`, so that a program that does not ask this does not carry their texts.
- **18. `console()`** gives the node of `stdout-path`, through aliases, and the options
  after the colon (`115200n8`); nothing if the tree does not say.
- **19. `node.text("model")`** is empty for a property that is not there or not text;
  `find` tells the two apart. `dma_address(node, address, size)` has a value only if the
  whole range lies in one window.

### `acpi`

```cpp
for (const acpi::table table : pc) std::println("{}", table.name());
for (const acpi::memory_piece piece : pc.memory_nodes()) ...
if (const auto input = pc.interrupt_input(4)) ... // where the old COM1 arrives
```

- **20. The translation may capture.** `basic_tables<Translate>` holds it, and `tables` is
  derived from the one with the function pointer, as large as today and with `init` as it
  was.
- **21. Going through** the tables, and `acpi::entries(table)` for the records of an MADT
  or an SRAT. For another table the caller says where its records begin; without that
  there are none. A record of length 0, or one that runs past its table, ends it. A loop
  over the tables computes each checksum as often as the list names a table, as `find`
  does: the one place where item 2's bound does not hold.
- **22. `memory_nodes()`** and `processor_nodes()` from the SRAT, entries in use only, and
  whether memory is only a place for more, or keeps its content without power.
  `topology` is not a dependency: a program adds them to a `machine` in a loop, since only
  it knows how it numbers its processors.
- **23. `interrupt_input(irq)`**: which I/O APIC, which of its inputs, and the polarity
  and trigger, with the MADT's overrides applied. Nothing if no I/O APIC begins at or
  below the input, if the number belongs to another interrupt (2, where the timer has
  moved there), or if the flags have a reserved value. How many inputs an I/O APIC has is
  in its registers, so the comment says to compare.
- **24. `acpi::search(mapped, address)`** finds the root pointer on its 16-byte steps in
  memory that the caller has mapped, whole and with both checksums good.
- **25. `list_processors(out, boot)`** fills the list as `processor_ids` does, and says
  whether it has them all. The wish was the exact number beside the list. Without room to
  tell doubles apart that number costs the square of the table, so it is known only when
  the list is complete. A table that is missing, or damaged on the way, makes it
  incomplete too. `madt().processors` keeps its meaning, which is another: it
  counts doubles, and those that could be plugged in later.

### `machine`

```cpp
machine::transfers<Memory, order, 4> transfers_; // a member of the driver

auto transfer = transfers_.device_writes(buffer); // takes the buffer
if (!transfer)
  return std::unexpected(describe(transfer.error())); // and it is still the caller's
transfer->give([&](vtr::dma_addr to) { disk_.read(to); });
if (!wait_until_done())
  return std::unexpected("the disk does not answer"); // the buffer stays in transfers_
return transfer->received(512);
```

- **26. The driver has the buffers, not the operation.** `transfers<Domain, Order, N>` is
  a member of the driver and holds up to `N` leases. `device_writes(buffer)` and
  `device_reads(buffer)` map one, take it only when they succeed, and give a handle.
  From `give` on, the device has the buffer: that begins before the callable runs, since
  it may ring the doorbell and then throw. Only two things end it. One is the handle's
  `received(n)` or `finished()`, the driver's word that the device is done: they unmap,
  then give the lease back. The other is `transfers_.device_stopped()`, its word that the
  device touches no memory any more, after a reset. A handle that ends in between, by a
  return, an exception or a cancelled coroutine, leaves the buffer where it is.
  `held_back()` counts those. A handle that ends before `give` unmaps, and the buffer
  goes back to its pool. The concept `dma_domain` does not change.
- **27. What follows from that:**
  - After `N` transfers that were given up, the next gets `dma_error::exhausted`. A
    driver that never resets its device runs out of transfers, not out of luck. A test
    does this more often than there are places.
  - `device_stopped()` while another handle is waiting: that buffer is the handle's
    again, and `received` gives an empty lease, since nobody knows what arrived. When the
    handle ends, the buffer goes back. An empty lease also answers a device that claims
    more than the buffer had room for: a count from a device is not trusted with a panic.
  - If `transfers` itself ends while the device has buffers, they go back to nobody: the
    memory is lost, not used twice. It does not panic, but a `buffer_pool` that ends after
    it does, because it misses a buffer. So a driver stops its device in its destructor,
    as the target program does.
  - A lease that was only borrowed has no owner to keep it from: the memory behind it must
    outlive the driver, as `lease::borrow` asks for static storage.
  - `device_writes` refuses a buffer that shares a cache line, with a new
    `dma_error::shares_a_line`. The only `switch` over `machine::dma_error`, on main and
    on `driver-apis`, is its own `describe`; the others are over `bcm2835`'s and
    `rp2350`'s types of the same name.
- **28. The order of memory is the board's.** `give` and `received` put the two barriers
  where they belong, and `Order` is a type with `before_device()` and `after_device()`:
  portable code names no barrier. It has no default, because a missing barrier shows on
  no PC.
- **29. The hazard that stays** is a wrong word: `device_stopped()` or `received()` while
  the device still writes. No library can check it. It takes a false statement in the
  driver, not a forgotten one. The drivers in `hal/` keep their own records of what is in
  flight and do not change.
- **30. `machine::console_on<Port>`**: `write` with the "characters lost" line, for one
  core, over the `Port` that `serial_line` has. The four HALs keep theirs, which also
  hold several cores apart.
- **31. `machine::board_check<Board, machine::has_dma, machine::has_console>`** fails to
  compile with one sentence for each part that is missing or has the wrong form.
  `has_mmio` is the third part.
- **32. `machine::testing::cached_memory<8192>`**: memory with a cache in front that only
  `clean` and `invalidate` bring together, and a count of accesses in the wrong order.
  The models in `dwc2` and `sdhci` stay.

### `pci`

Built on batch 15's `pci::host`.

- **33. `device.kind()`** and the names in `pci::kind` (`nvme`, `ahci`, `xhci`,
  `ethernet`, `bridge`, ...), with `describe`. A kind may leave the programming interface
  open. `pc.first(pci::kind::nvme)` works beside a function, and `pci::kind::any` is
  every device. There is no `==`: a name that leaves something open would make it lie.
- **34. `bridge()`, `msix()` and `msi()`** give an optional. `read_msix` stays.
- **35. `pci::reset_below(port, storage, now, sleep)`** saves, resets, waits and restores
  what the first 256 bytes of the configuration space held, whoever assigned it: the
  header, MSI, and the control registers of MSI-X and PCI Express. `port_above` finds the
  port.
  It takes no mapper for the MSI-X table, which lies in a BAR. The driver starts again
  after a reset in any case, and `send_interrupts` is one of its lines; saving the table
  would need every device's BAR mapped at once. The result counts the functions whose
  table is empty now.
  What a function did not say before the reset cannot come back. For a device that may
  fall silent, `saved_functions` is filled while it is well, and `subtree_reset` takes it.
  If another device answers in the place, it gets nothing.
- **36. A topology on the caller's memory**, `topology_view` over a span; `topology<N>`
  stays. No growing one: it is used before there is a heap.
- **37. `enumerate(access, first_bus, visit)`**, and `sim_config` takes its reset values
  at the program's first write, where nobody called `snapshot()`. `host::all` still begins
  at bus 0: no platform here has another.
- **`register_window::most`** left out means all of the BAR. It meant none of it, so that
  every read of a driver that named no limit gave all ones.

## Order

1. `regs`, `topology`, `devicetree`: nothing outside the claim is touched.
2. `acpi`, `machine`.
3. `pci`.

The six target programs were written before the code, and each is its library's example
now. Parsers that gain a walk (`devicetree`, `acpi`) gain it in their fuzz targets in the
same commit.
The gates run once, at the end of all three.

## What needs another's file

| file | what | without it |
|---|---|---|
| `hal/linux/topology-linux` | item 13 | the two wishes stay open |
| `hal/barrier` | a type `dma_order` with item 28's two functions | the board writes it, two lines |
| `platforms/aarch64-uefi`, `aarch64-kernel` | items 14 to 18 in the place of their own loops | the differences in Context stay |

The third changes what an image does. It is an item of its own in phase 12m ("The AArch64
platforms ask `devicetree` for memory, processors and console"), after this batch, with
its own check on QEMU.

## Not now

- **More than 256 processors in `topology`.** `max_cpus` is fixed when the library is
  compiled, and `plan/rules.md` ("Between embedded and general purpose") wants sizes that
  depend on the machine to be run-time values. The library counts what does not fit, so a
  larger server is told, not served. It is not cheap to change: `cpu_set` is a value with
  its bits inside, and a `machine` holds its lists inside too, so both need memory from
  somewhere, in kernels before there is a heap. It is an item of its own in phase 12m.
  Nothing here makes it harder: the new calls are ranges, and no program written with
  them has a loop up to `max_cpus`.
- A device tree's changes (overlays), and a writer.
- The SLIT's distances, hot plug, AML.
- Converting the drivers to fields as values.
- One mapping over several buffers.

## Consequences

- Two ways to name a register's field exist side by side. New drivers use the new one, and
  the guides show only that.
- `devicetree` gives two answers to "every node", by the name of the call. The README has
  them side by side.
- To be revisited if a second operating system knows a quota (item 13), or if a driver
  outside the examples wants item 26.

## Evidence

Item 4 was tried in a scratch file, 2026-12-24, with Clang 20 and GCC 14 at `-O2` for
x86-64: `set(control::enable, true)` through a field that is a value has the same load,
mask, or and store as the line written by hand, and one load more for the base address
that the block holds. `set` of a write-1-to-clear or a read-only field is refused.

What was built was compared with main without it, 2026-12-24. An image that uses none of
it pays nothing: `hello_web` has 32 bytes of code less on `kvm-x86_64` and the same
section sizes on `qemu-aarch64`, and `guides_nvme_demo` has 32 bytes less on
`kvm-x86_64`. The restore and the reset below a bridge have run on the simulated bus
only.
