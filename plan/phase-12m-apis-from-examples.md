# Phase 12m: APIs from their examples (M5c)

Added on 2026-12-23 with phase 12l, at the owner's request (quoted in full in
`plan/phase-12l-usage.md`): "for the ones where that isn't the case, we should put them
into a new phase for improving the APIs itself from the perspetive of a shippable highly
concise and understandable example."

Claude's reading: this phase takes each component that 12l graded "informed demo" and
reshapes its API until the example 12l wanted to write is the example it can write. The
example comes first, as a specification, as the collector's source does in 12i. Placement
is milestone M5c, decided by the lead (12l says why).

**Reached when** every component 12l graded "informed demo" has met the rubric of 12l
(regraded shippable, with its guide and examples rewritten to the new API), or has an
open item here that the lead closed with the reason, recorded in its guide's "Where it
stands".

## How each item runs

1. **The target example.** Written in the component's `examples/`, as its author would
   want to write it: 12l's first program and the real-world tasks, with no friction from
   12l's list. It is compiled and run in a test only once the API supports it.
2. **The API change, measured.** Each friction is closed in the library, with the
   project's invariants kept: pay-for-use (`footprint.py diff` on the programs that use
   the component and on one that links it without the changed part), no buffer waits
   (decision 0124), errors by decision 0096, three implementations of an I/O
   abstraction. A change to a public API's shape that other components share (an I/O
   concept, the executor, the error kinds) gets a decision record first.
3. **Callers converted** in the same batch: other components, the platforms, hello-web,
   the collector, the twins. The component's CHANGELOG names each breaking change.
4. **Regraded** by 12l's rubric. The guide and examples are rewritten to the new API, and
   the grade in 12l's index (libraries/USAGE.md) changes.

Work is batched by area, as in 12l. A batch starts once 12l's batch for that area has
graded its components. Batches whose components share an API (the web stack, the network
stack) go together.

## Items

- [ ] One item per component 12l grades "informed demo", added by 12l's batch, holding
      its friction list (each friction the example line that shows it and the rubric
      point it breaks) and the target example's path.
- [ ] Shared: the errors of a small library say what happened. Several components give an
      `enum class error` and no text, so each program writes the same `switch`. Components
      whose guides show it cite this item instead of asking for it alone: `wav`
      ([guide](../libraries/media/wav/USAGE.md)) and `serial-bus`'s `device_error`, by way
      of `ti` ([guide](../hal/ti/USAGE.md)). Wanted: `describe(error)` beside each
      `enum class error`, the function that a decision 0096 domain has already
      (`.claude/rules/errors.md`, "Throwing"), linked only when it is called.
      - `return "a damaged WAV file";` breaks 2: wanted `describe(used.error())`.
      - `return "nothing at this address: check the wiring and the address pin";` breaks
        2: wanted `describe(reading.error())`.
- [ ] Shared: register models where a user can include them. A model in a driver's
      `tests/` cannot be included by a program outside the repository, so nobody can test
      a program without the part. It is so for `ti` ([guide](../hal/ti/USAGE.md)),
      `sciosense`, `skyworks`, `bcm2835` and `rp2350`, whose examples include `../tests/`.
      Recommended: move each model to include/vtr/NAME/testing/ as it is. It is the tree's
      rule for a model that a second component uses (`.claude/rules/drivers.md`), and the
      GPSDO HAT's twin is that second user for some
      (`platforms/rp2350-gpsdo-hat/CMakeLists.txt`, held in
      `tools/check-deps/foreign-includes.json`).
      - `#include "../tests/tmp117_model.hpp"` breaks 5: wanted
        `#include <vtr/ti/testing/tmp117_model.hpp>`.

Each batch of 12l appends its components' items under its own heading below.

### Batch 1, core

### Batch 2, I/O and the runtime's corners

### Batch 3, the web stack

### Batch 4, the network stack, lower layers

### Batch 5, the network services

### Batch 6, security

### Batch 7, storage

### Batch 8, time

### Batch 9, platform, the machine

- [ ] `machine` ([guide](../libraries/platform/machine/USAGE.md)): a console in one line,
      and a mapping that ends itself. Target example: examples/machine_target.cpp (new):
      the disk driver of `examples/machine_dma.cpp` in six lines, on a model of a cache
      that the library brings.
      - `for (const char c : text)` breaks 1: wanted `machine::console_on<uart>`; the four
        HALs write the same class.
      - `memory.unmap(buffer, direction);` breaks 1: wanted
        `const auto mapped = memory.map(buffer);`.
      - `if (!machine::owns_dma_lines<Memory>(buffer, 0, buffer.tailroom())) // all that map covers`
        breaks 4: wanted a `map` that refuses such a buffer.
      - `device.read(*address);` breaks 4: wanted a hand-over that has the two barriers,
        `memory.give(buffer, doorbell)`.
      - `static void copy_lines(std::span<const std::byte> s, const auto& from, auto& to) noexcept {`
        breaks 4: wanted `machine::testing::cached_memory<8192>`; the tests of `dwc2` have
        such a model of their own.
      - "implements what its compositions use from this list" breaks 2: wanted a type to
        start from, that names each part still missing.
      - Holds 3: the board, the port and the domain are types of the user's own.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `regs` ([guide](../libraries/platform/regs/USAGE.md)): registers and fields said
      once, and named without `.template`. Target example: examples/regs_target.cpp (new):
      the serial port of `examples/regs_hello.cpp`, with a wait that has its bound built
      in, and a model whose FIFO is a lambda.
      - `using fifo_full = field<flags, 5, 1, access::ro, bool>;` breaks 1: wanted
        `using fifo_full = bit<5>;` inside `flags`.
      - `for (int looks = 1; uart.template get<flags::fifo_full>(); ++looks)` breaks 1:
        wanted `uart.get(flags::fifo_full)`.
      - `if (looks == 1'000'000)` breaks 4: wanted
        `uart.wait_until(flags::fifo_full, false, 5ms)`, on the board's clock.
      - `using write_error = field<control, 29, 1, access::w1c, bool>;` breaks 4: wanted
        the use of a flag that `fields` does not list refused by the compiler.
      - `static void take(void* self, sim_space<2>::slot&, std::uint64_t byte) noexcept {`
        breaks 1: wanted a lambda that captures the model.
      - `const char* text_of(fault_kind kind) {` breaks 2: wanted
        `describe(port.chip.first_fault())`, as the shared item on errors asks.
      - "`modify` can set every field of the register" breaks 4: wanted `set` of a
        read-only field or a flag refused inside `modify` too.
      - "indexed register arrays" breaks 4: wanted
        `dma.set<control::enable>(channel, true)`.
      - Holds 3: the bench, a trace, a fixed address and one found at run time are each
        another bus, and the driver does not change.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/asm_probe.cpp`.
- [ ] `devicetree` ([guide](../libraries/platform/devicetree/USAGE.md)): the questions
      that every image asks, answered in one call each. Target example:
      examples/devicetree_target.cpp (new): what `examples/devicetree_board.cpp` prints,
      and the free memory, from a boot loader's pointer, in ten lines.
      - `return property ? property->string().value_or("?") : "?";` breaks 1: wanted
        `node.text("model")`.
      - `if (text(node, "device_type") == "memory")` breaks 4: wanted `tree.memory()`,
        `tree.cpus()` and `tree.console()`.
      - `if (status != "?" && status != "okay" && status != "ok")` breaks 4: wanted
        devices in use only, unless asked.
      - `const auto clock = tree.clock_rate(node, 0);` breaks 5: wanted no answer behind a
        clock controller, and the controller named instead.
      - `if (const auto bus = tree.dma_address(port->node, buffer))` breaks 4: wanted
        `tree.dma_address(node, address, size)`.
      - `return true; // go on to the next node` breaks 2: wanted
        `for (dt::node node : tree.nodes())`.
      - `size = size << 8 | std::to_integer<std::uint32_t>(address[i]);` breaks 1: wanted
        `dt::blob::at(address, limit)`; the two AArch64 platforms do the same by hand.
      - "a caller leaves the reserved regions out itself" breaks 4: wanted
        `tree.usable_memory()`.
      - "`interrupt` reads `interrupts` only" breaks 5: wanted both properties read.
      - Holds 3: a file, a boot loader's pointer and a fuzzer's bytes go in the same way.
  - [ ] Defect: `blob::interrupt` answers nothing for a node with `interrupts-extended`,
        which the specification puts before `interrupts` when a node has both. No tree of
        the fuzz corpus has the property; a test needs one that does.
  - [ ] Defect: `blob::clock_rate` takes any provider without a `clock-frequency` for a
        gate and answers with the rate of that provider's first clock. A PL011 on
        `<&cprman 19>`, with the controller fed by a 19.2 MHz oscillator, gives 19200000
        (a review's tree), a baud rate that is wrong with no sign.
        Callers: `examples/web-app/rpi.cpp` and the demos of `platforms/aarch64-kernel`.
- [ ] `acpi` ([guide](../libraries/platform/acpi/USAGE.md)): every table that is there,
      and the near memory of a processor. Target example: examples/acpi_target.cpp (new):
      the tables of `examples/q35-tables.bin` by name, and its two nodes with their memory
      and processors, in one loop each.
      - `std::vector<piece> memory;` breaks 3: wanted a translation that captures.
      - `constexpr char names[][5] = {"HPET", "SRAT", "TPM2"};` breaks 4: wanted
        `for (auto table : pc) std::println("{}", table.name());`.
      - `void each_entry(std::span<const std::byte> table, std::size_t at, auto f) {`
        breaks 4: wanted `for (auto entry : acpi::entries(srat))`.
      - `const auto node = acpi::load<std::uint32_t>(bank.data() + 2);` breaks 1: wanted
        `pc.memory_nodes()`, which could fill a `topology::machine`.
      - `for (std::uint64_t at = 0xe'0000; at < 0x10'0000; at += 16) // where a BIOS leaves it`
        breaks 1: wanted `pc.search(mapped)`.
      - `const unsigned count = pc.processor_ids(std::span(ids).first(most), boot);`
        breaks 2: wanted the number that there are, beside the list.
      - "the first I/O APIC (further I/O APICs, overrides, NMI sources" breaks 4: wanted
        `pc.interrupt_input(4)`, for a legacy interrupt.
      - `std::println("no ACPI tables here");` breaks 2: wanted
        `acpi::describe(tables.error())`, as the shared item on errors asks.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `pci` ([guide](../libraries/platform/pci/USAGE.md)): from a class of device to its
      mapped registers and interrupts in one call, and names for what the specification
      numbers. Target example: examples/pci_target.cpp (new): the board and the disk of
      `examples/pci_assign.cpp`, the disk started in three lines, and started again after
      a reset by the same three.
      - `std::string_view kind(std::uint8_t class_code) {` breaks 4: wanted
        `device.kind()` and `pci::kind::nvme`.
      - `std::print(" to bus {}", device.read8(pci::reg::secondary_bus));` breaks 2:
        wanted `device.bridge()->secondary`.
      - `if (pci::msix_info vectors; device.read_msix(vectors))` breaks 2: wanted
        `if (const auto msix = device.msix())`.
      - `if (!registers || !device.read_msix(msix) || msix.table_bar != 0 || !msix.table_fits(bar))`
        breaks 1: wanted `pci::open(device, host, map)`, or a reason.
      - `found.restore(b, port);` breaks 4: wanted a reset that saves, waits for each
        device behind a switch and restores, with the interrupts too, also where the
        firmware gave the addresses.
      - `pci::topology<16> found;` breaks 1: wanted a topology on memory of the caller's,
        or one that grows.
      - `pc.snapshot(); // a reset brings back these registers` breaks 5: wanted registers
        kept from the building, and a reset that takes vendor 0 for no answer.
      - `pci::enumerate(access, [&](pci::device<pci::ecam_access>& device) {` breaks 4:
        wanted the first bus as an argument.
      - Holds 3: a file, a window and a simulated machine are one `config_access` each.
      - Held by the release check: `tests/pcie_test.cpp`, `tests/topology_test.cpp`.
  - [ ] Defect: `secondary_reset` answers `done` for a device whose vendor reads 0000,
        which `pci::absent()` calls absent, and for a port with a switch once the switch
        answers: a card behind it that needs 250 ms loses what `restore` writes, with no
        sign (a review's program: BAR 0xc0000000 before, 0 after, on `sim_config`).
- [ ] `topology` ([guide](../libraries/platform/topology/USAGE.md)): sets that can be gone
      through, and the groups that share a cache in one call. Target example:
      examples/topology_target.cpp (new): the plans of `examples/topology_workers.cpp` and
      `examples/topology_nodes.cpp` with no loop up to `max_cpus`.
      - `for (unsigned id = 0; id < topo::max_cpus; ++id)` breaks 1: wanted
        `for (unsigned id : workers)`.
      - `if (ours.contains(id) && !its_core.contains(id))` breaks 1: wanted
        `const cpu_set work = ours - its_core;`.
      - `if (cache.level == 3 && !(workers & cache.shared).empty()) {` breaks 4: wanted
        `for (cpu_set group : pc.groups(workers, 3))`, each worker in one.
      - `pc.cpus[pc.cpu_count++] = {.id = id, .core = static_cast<std::uint16_t>(id % 16)};`
        breaks 1: wanted `machine::uniform({.packages = 1, .cores = 16, .threads = 2})`,
        and an `add_cpu` that counts as `add_cache` does.
      - "a limit on CPU time (a container's quota)" breaks 4: wanted `m.cpu_time`, in
        processors.
      - "Device locality (which node a NIC or its queues are attached to)" breaks 4:
        wanted `m.node_of(device)`.
      - "distinct caches; others are counted in `caches_ignored`" breaks 5: wanted room
        for the caches of 256 processors.
      - Holds 2: the plans read as what they decide, and a wrong list is refused whole.
      - Holds 3: a machine from Linux, from a test or from a kernel is the same struct.
  - [ ] Defect: `max_caches` is 64 where `max_cpus` is 256. `topology-linux` adds each
        CPU's caches in turn, so with a level 1 pair and a level 2 to a core the table is
        full after some 21 cores, and `cache_of(id, 3)` is `nullptr` for the CPUs whose
        level 3 cache comes later. A fake sysfs tree of 32 cores in four groups would show
        it. Read from the code, not seen on a machine.

### Batch 10, platform, the buses

### Batches 11 and 12, audio, signals and pictures

- [ ] `color` ([guide](../libraries/media/color/USAGE.md)): hex in and hex out, and a
      blend that names its space once. Target example: examples/color_target.cpp (new):
      the tints of a brand color with the contrast of each, in five lines from `"#c2185b"`
      to hex, with no pixel format and no hue set by hand.
      - `encode<b8g8r8x8>(flat)` breaks 2: wanted `to_hex(flat)`, and a hex literal or
        parser on the way in.
      - `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: wanted no line.
      - `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: wanted
        `mix<oklch>(blue, yellow, t)`.
      - `(std::max(ya, yb) + 0.05) / (std::min(ya, yb) + 0.05)` breaks 4: wanted
        `contrast(a, b)`.
      - `shade[0] += step; // lightness` breaks 2: wanted a name for each coordinate.
      - "wants lookup tables for 8- and 10-bit inputs, which the library does not build
        yet" breaks 4: wanted a table that the library builds for a pixel format; a
        `gamut_map` takes about 20 us for a color that does not fit.
      - Holds 3: another space, white, number type or pixel format is another template
        argument or a struct of the user's own, and no call changes.
  - [ ] Defect: greys and white converted to Oklch come out with a chroma of 1e-8 to 4e-8
        and hue 89.88, not hue 0 as the README had it, so `mix` turns a tint of
        `color<srgb>{0.9f, 0.1f, 0.2f}` peach (`#f4a971` halfway to white) instead of pink
        (`#fd9e99` with the hue missing). A test of greys in every polar space would show
        it. CSS Color 4 treats a chroma this small as a missing hue.
- [ ] `wav` ([guide](../libraries/media/wav/USAGE.md)): a sound and a file, instead of a
      header and bytes. Target example: examples/wav_target.cpp (new): the chime written
      in one call, and the meter's file read with one loop over blocks of samples, both
      over a file the caller opened, or memory.
      - `vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header))`
        breaks 1: wanted `wav::write(file, format, sound)`.
      - `std::array<std::byte, 80> header; // the longest there is` breaks 1: wanted no
        header in the program, or a named size.
      - `const auto used = reader.feed(std::span(bytes).first(got));` breaks 1: wanted
        `wav::reader reader(source);`.
      - `const auto block = bytes.size() / sample_bytes * sample_bytes;` breaks 1: wanted
        `for (auto block : reader.samples())`.
      - Texts for its errors: the shared item above.
      - `wav::write_header(format, frames + samples.size() / format.channels, header)`
        breaks 4: wanted a writer whose `finish()` puts the length in.
      - "An odd payload needs a pad byte" breaks 4: wanted a writer that adds it.
      - "a length of 0xFFFFFFFF, which programs that write to a pipe leave" breaks 4:
        wanted a reader that then reads to the end of the file, and one that accepts a
        RIFF length without the last pad byte.
      - Holds 3: files, memory and streams are all fed the same way, and a new encoding or
        channel count is a field of `description`.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/test.cpp`.

### Batches 13a to 13c, the Linux, Windows, firmware and hypervisor backends

### Batch 14, CPUs and SoCs

### Batch 15, device drivers

- [ ] `ti` ([guide](../hal/ti/USAGE.md)): the register models where a user can include
      them, and a DAC that takes volts.
      Target example: examples/ti_target.cpp (new): the thermometer and the voltage, with
      the bench from public headers.
      - Its two models, and texts for its errors: the shared items above.
      - `std::round(volts / reference * 65536)` breaks 4: wanted `dac.write_volts(3.3)`.
      - `{.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz}`
        breaks 1: wanted `dac8830::dac dac(controller, 0);`.
      - Holds 3: the bus and the delay are types that the caller gives, so the same
        program runs on the model and on a board.
