# regs

Status: experimental (0.1.0).

Names: target `vtr::regs`, include `<vtr/regs/...>`, namespace `vtr::regs`.

Typed device registers for drivers: a register is a type with an offset, a width and an
access, and a block over a bus does only what each access allows, checked when the driver
compiles. Portable, header-only and without allocation. It maps no memory, waits for
nothing and holds no barrier instruction. [USAGE.md](USAGE.md) shows it in use.

- Registers of 8, 16, 32 and 64 bits; fields with an access and a value type of their own
  (`bool`, an enumeration, an integer).
- Read-modify-write that writes listed W1C, W1S and self-clearing fields back as 0, so
  changing a control bit neither clears a pending flag nor starts a reset again.
- Native memory-mapped access at a run-time or a compile-time address, with hooks for a
  platform's barriers.
- A bus that reports every access, for logs and tests.
- A simulated register space with the access semantics, device-side hooks and a fault for
  each access that hardware would not accept.

API: `vtr/regs/regs.hpp` (`access`, `reg`, `field`, `field_list`, `value`, `block`; the
buses `mmio_bus`, `fixed_mmio_bus`, `traced_bus` and the concept `regs::bus`),
`vtr/regs/sim.hpp` (`sim_space`, `sim_fault`, `fault_kind` and its text,
`describe(kind)`).

| Access | Allowed | Refused (does not compile) |
|---|---|---|
| `ro` read only | `read`, `get` | `write`, `set`, `modify` |
| `wo` write only | `write`, `set` of an `rw` field (written whole) | `read`, `get`, `modify` |
| `rw` read-write | `read`, `write`, `modify`, `get`, `set` | |
| `w1c` write one to clear | `read`, `write`, `get`, `clear` | `modify`, `set` |
| `w1s` write one to set | `read`, `write`, `get`, `trigger` | `modify`, `set` |
| `rc` read to clear | `read` | `write`, `modify`, `get` (the read would consume the other fields) |
| `sc` self-clearing | `read`, `write`, `get`, `trigger` | `modify`, `set` |

A read-write register may hold fields of the other kinds, listed in `using fields =
field_list<...>`. `clear` and `trigger` work on them and keep the control bits. A register
with an `rc` field cannot be modified or pulsed, nor any of its fields read alone.

The simulated space: a W1C write clears, an RC read clears, a W1S or SC write sets;
`on_read` answers a read (a FIFO), `on_write` sees a write (a doorbell); `peek`, `poke`
and `raise` are the device's side. An access where no register is, of another width, a
read of a write-only register or a write of a read-only one is a fault, and a failed read
returns all ones.

Examples: `examples/regs_hello.cpp` (a serial port says hello),
`examples/regs_control.cpp` (one bit changed beside error flags, every access printed),
`examples/regs_model.cpp` (a driver against a slow device, and its mistakes),
`examples/regs_board.cpp` (the driver at a chip's address; `kernel_guides_virt_qemu` boots
the form whose address is known at run time).

Untrusted input: none (device registers are read by drivers, which validate them).
Footprint gate: `regs_footprint`.

## Ownership, cancellation, allocation

Nothing is allocated. A `block` holds its bus by value (a pointer or nothing); a
`sim_space` holds its registers in place, and its `bus()` points at it.

## Limits and frames

`sim_space<N>`: N registers, found by a linear search (a test model, not a hot path).
Registers are aligned to their width. No coroutines.

## Known hazards

- An unlisted flag is cleared by `modify`, and by `set`, `trigger` and the `clear` of
  another flag: `fields` is optional, and a read-write register holding W1C or
  self-clearing bits that are not listed is written back as read. Listing them is the
  driver's duty; nothing checks the hardware's layout.
- Inside its callback `modify` can set every field of the register, whatever the field's
  access: a W1C field set there is written as 1, and cleared.
- `modify`, `set`, `clear` and `trigger` on a read-write register are a read and a write.
  Nothing excludes an interrupt handler between them.
- `fixed_mmio_bus` and `mmio_bus` assume the mapping is uncached device memory (the
  platform's `mmio_mapper`); over cached memory the accesses are not device accesses.

## Not supported

- Registers wider than 64 bits, and indexed register arrays (a driver computes the
  offset type per index).
- Big-endian devices (no byte swapping in the buses).
- Waiting for a bit: the loop and its bound are the driver's.

## Verification

- `regs_test`: each access policy's semantics through the simulated space; listed W1C bits
  kept by `modify` and `set` (and cleared when unlisted); `clear`, `trigger`,
  read-to-clear; FIFO and command hooks; every fault kind; the traced bus's order; the
  native bus over memory.
- `regs_refused_1` to `_9`: refused operations, one for each rule of the table, fail to
  compile; `regs_refused_0` compiles the allowed ones.
- `regs_asm_check`: at -O2 with GCC 14 and Clang 20 for x86-64, a statically selected
  write is one `mov` to the fixed address, a `clear` one `mov` of the bit, a field `set` a
  load, the mask and or, and a store; through a run-time base, one `mov` at base + offset.
- The examples' output, line for line.
- The mutation specs, each killed by `regs_test` or the refused case they name, are in
  `tests/mutations.json`.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, not pinned), clang 20 optimized (linux-clang),
median of 5 per run, fastest of 3 runs, under the machine lock at a load average of 1.0
to 1.2 (`regs_bench`, over ordinary memory):

| Benchmark | ns/op |
|---|---|
| set a 3-bit field (typed, `mmio_bus`) | 2.7 |
| set a 3-bit field (hand-written volatile) | 2.7 |

The assembly check shows why they are the same (Verification).
