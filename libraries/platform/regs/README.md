# regs

Status: experimental (0.1.0).

Names: target `vtr::regs`, include `<vtr/regs/...>`, namespace `vtr::regs`.

Typed device registers for drivers: a register is a type with an offset, a width and an
access, and a block over a bus does only what each access allows, checked when the driver
compiles. Portable, header-only and without allocation. It maps no memory and holds no
barrier instruction. [USAGE.md](USAGE.md) shows it in use.

- Registers of 8, 16, 32 and 64 bits; fields with an access and a value type of their own
  (`bool`, an enumeration, an integer), as values that take their access from the register.
- Read-modify-write of one field or several that writes the W1C, W1S and self-clearing
  bits back as 0, so changing a control bit neither clears a pending flag nor starts a
  reset again.
- A wait for a field, bounded by any clock.
- Arrays of register groups, such as the channels of a DMA controller.
- Native memory-mapped access at a run-time or a compile-time address, with hooks for a
  platform's barriers.
- A bus that reports every access, for logs and tests.
- A simulated register space with the access semantics, device-side hooks and a fault for
  each access that hardware would not accept.

API: `vtr/regs/regs.hpp` (`access`; `reg` with `bit`, `bits` and the special bits `ro`,
`w1c`, `w1s`, `rc`, `sc`; `field`, `field_list`, `value`, `change`, `block`; the buses
`mmio_bus`, `fixed_mmio_bus`, `traced_bus` and the concept `regs::bus`),
`vtr/regs/wait.hpp` (`wait_until`), `vtr/regs/array.hpp` (`array`, `at`, `offset_bus`),
`vtr/regs/sim.hpp` (`sim_space`, `on_read`, `on_write`, `sim_fault`, `fault_kind` and its
text, `describe(kind)`).

| Access | Allowed | Refused (does not compile) |
|---|---|---|
| `ro` read only | `read`, `get` | `write`, `set`, `modify` |
| `wo` write only | `write`, `set` of an `rw` field (written whole) | `read`, `get`, `modify` |
| `rw` read-write | `read`, `write`, `modify`, `get`, `set` | |
| `w1c` write one to clear | `read`, `write`, `get`, `clear` | `modify`, `set` |
| `w1s` write one to set | `read`, `write`, `get`, `trigger` | `modify`, `set` |
| `rc` read to clear | `read` | `write`, `modify`, `get` (the read would consume the other fields) |
| `sc` self-clearing | `read`, `write`, `get`, `trigger` | `modify`, `set` |

A read-write register may hold bits of the other kinds, in one of two forms: named in the
register's type (`reg<0x10, std::uint32_t, access::rw, w1c<29, 30>>`), its fields then
values (`static constexpr bit<29> write_error{};`, used as `block.clear(write_error)`); or
fields that are types with an access of their own (`using write_error = field<control, 29,
1, access::w1c>;`, used as `block.clear<write_error>()`), listed in `using fields =
field_list<...>`. `clear` and `trigger` work on them and keep the control bits. A register
with an `rc` field cannot be modified or pulsed, nor any of its fields read alone.

The simulated space: a W1C write clears, an RC read clears, a W1S or SC write sets;
`on_read` answers a read (a FIFO), `on_write` sees a write (a doorbell); `peek`, `poke`
and `raise` are the device's side. An access where no register is, of another width, a
read of a write-only register or a write of a read-only one is a fault, and a failed read
returns all ones.

Examples: `examples/regs_hello.cpp` (a serial port says hello),
`examples/regs_control.cpp` (bits changed beside error flags, every access printed, and
one channel of sixteen),
`examples/regs_model.cpp` (a driver against a slow device, and its mistakes),
`examples/regs_board.cpp` (the driver at a chip's address; `kernel_guides_virt_qemu` boots
the form whose address is known at run time).

Untrusted input: none (device registers are read by drivers, which validate them).
Footprint gate: `regs_footprint`.

## Files

- `include/vtr/regs/regs.hpp`: registers, fields, values, the block and the native buses.
- `include/vtr/regs/wait.hpp`: the bounded wait for a field.
- `include/vtr/regs/array.hpp`: groups of registers that a device has several times.
- `include/vtr/regs/sim.hpp`: the simulated register space.

## Ownership, cancellation, allocation

Nothing is allocated. A `block` holds its bus by value (a pointer or nothing); a
`sim_space` holds its registers and their hooks in place, and its `bus()` points at it.
What a hook captures by reference outlives the space.

## Limits and frames

`sim_space<N>`: N registers, found by a linear search (a test model, not a hot path).
Registers are aligned to their width. A hook is trivially copyable and at most two
pointers large. No coroutines. `wait_until` holds the core until the field is as wanted or
the clock has passed the limit. `at` panics when there is no such group.

## Known hazards

- An undeclared flag is cleared by `modify`, `set`, `trigger` and the `clear` of another
  flag: a read-write register is written back as read, but for the bits that its type or
  its `fields` list says are flags. Using a flag that is a field and not in the list does
  not compile; a flag that nothing in the driver mentions stays unnoticed.
- A callback of `modify` that takes `value<R>&` can set every field of the register,
  flags too: a W1C field set there is written as 1, and cleared. One that takes `auto&`
  gets a `change<R>`, which refuses that.
- A register that mixes the two forms, a `fields` list and fields that are values, keeps
  the flags of both; which access a field has then depends on where one looks. Use one.
- `modify`, `set`, `clear` and `trigger` on a read-write register are a read and a write.
  Nothing excludes an interrupt handler between them.
- `fixed_mmio_bus` and `mmio_bus` assume the mapping is uncached device memory (the
  platform's `mmio_mapper`); over cached memory the accesses are not device accesses.

## Not supported

- Registers wider than 64 bits.
- Big-endian devices (no byte swapping in the buses).
- A wait that lets other tasks run: a driver on an executor waits with a timer.

## Verification

- `regs_test` (11 cases): each access policy through the simulated space, flags in a
  `fields` list, FIFO and command hooks, each fault kind, a space that is full, the traced
  and the native bus.
- `regs_values_test` (12 cases): fields that are values, what each operation reads and
  writes, `wait_until` at its limit, the first and the last group of an array and the one
  after it, hooks that are lambdas.
- `regs_refused_1` to `_16`: refused operations fail to compile; `regs_refused_0` compiles
  the allowed ones.
- `regs_asm_check`: at -O2 for x86-64, with the compiler of the build, a write to a fixed
  address and a `clear` are one `mov`; a `set`, of one field or two, a load, two bit
  operations and a store.
- The examples' output, line for line. The mutation spec is `tests/mutations.json`.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, not pinned), clang 20 optimized (linux-clang),
median of 5 per run, fastest of 3 runs, under the machine lock at a load average of 1.0
to 1.2 (`regs_bench`, over ordinary memory):

| Benchmark | ns/op |
|---|---|
| set a 3-bit field (typed, `mmio_bus`) | 2.7 |
| set a 3-bit field (hand-written volatile) | 2.7 |

The assembly check shows why they are the same (Verification).
