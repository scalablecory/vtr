# regs

Status: experimental (0.1.0).

Names: target `vtr::regs`, include `<vtr/regs/...>`, namespace `vtr::regs`.

Typed device registers for drivers. `vtr/regs/regs.hpp`: a register is a type deriving
from `reg<Offset, Word, access>`; a field is `field<Reg, Lsb, Width, access, Value>`.
`block<Bus>` performs only what each access allows, at compile time:

| Access | Allowed | Refused (does not compile) |
|---|---|---|
| `ro` read only | `read`, `get` | `write`, `set`, `modify` |
| `wo` write only | `write`, `set` (written whole) | `read`, `get`, `modify` |
| `rw` read-write | `read`, `write`, `modify`, `get`, `set` | |
| `w1c` write one to clear | `read`, `write`, `get`, `clear<F>` | `modify`, `set` |
| `w1s` write one to set | `read`, `write`, `get`, `trigger<F>` | `modify`, `set` |
| `rc` read to clear | `read` | `write`, `modify`, `get` of a field (the read would consume it) |
| `sc` self-clearing | `read`, `write`, `trigger<F>` | `modify`, `set` |

A read-write register may hold fields of other kinds. Listed in `using fields =
field_list<...>`, its W1C, W1S and self-clearing fields are written back as 0 by
`modify`, `set`, `clear` and `trigger`, so changing a control bit neither clears a
pending status bit nor re-triggers a running reset; a register with an `rc` field cannot
be modified or pulsed.

Buses (`regs::bus`): `mmio_bus<Barriers>` (a base pointer), `fixed_mmio_bus<Base,
Barriers>` (a compile-time base: the statically selected device), `traced_bus<Inner,
Sink>` (reports every access), and `sim_space<N>::bus()` from `vtr/regs/sim.hpp`.
`Barriers` supplies hooks around each access; `no_barriers` adds nothing, and the
instructions a device needs come from `hal/` (portable code names none).

`vtr/regs/sim.hpp`: `sim_space<N>`, N declared registers with their access semantics (a
W1C write clears, an RC read clears, a W1S or SC write sets), device-side hooks per
register (`on_read` for a FIFO, `on_write` for a doorbell or a command), `peek`, `poke`
and `raise` for the device model, and a fault for each access hardware would not accept
(no register there, another width, a read of a write-only register, a write of a
read-only one); a failed read returns all ones.

Untrusted input: none (device registers are read by drivers, which validate them)
Footprint gate: `regs_footprint`

## Ownership, cancellation, allocation

Nothing is allocated. A `block` holds its bus by value (a pointer or nothing); a
`sim_space` holds its registers in place.

## Limits and frames

`sim_space<N>`: N registers, found by a linear search (a test model, not a hot path).
Register words are 8, 16, 32 or 64 bits; registers are aligned to their width. No
coroutines.

## Known hazards

- `fields` is optional: a read-write register holding W1C or self-clearing bits that are
  not listed is written back as read, so `modify` clears its pending W1C bits. Listing
  them is the driver's duty; nothing checks the hardware's layout.
- `fixed_mmio_bus` and `mmio_bus` assume the mapping is uncached device memory (the
  platform's `mmio_mapper`); over cached memory the accesses are not device accesses.

## Not supported

- Registers wider than 64 bits, and indexed register arrays (a driver computes the
  offset type per index).
- Big-endian devices (no byte swapping in the buses).

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, not pinned), clang 20 optimized (linux-clang),
median of 5 per run, fastest of 3 runs, under the machine lock at a load average of 1.0
to 1.2 (`regs_bench`, over ordinary memory):

| Benchmark | ns/op |
|---|---|
| set a 3-bit field (typed, `mmio_bus`) | 2.7 |
| set a 3-bit field (hand-written volatile) | 2.7 |

The same, as the assembly check shows (Verification): the typed write is the volatile
read-mask-or-write.

## Verification

- `regs_test`: each access policy's semantics through the simulated space; `modify` and
  `set` keeping a listed W1C bit pending (and the same register unlisted clearing it);
  `clear` writing one W1C bit; `trigger` keeping control bits; read-to-clear; FIFO and
  command hooks; every fault kind; the traced bus's order; the native bus over memory.
- `regs_refused_1` to `_9`: each refused operation of the table fails to compile;
  `regs_refused_0` compiles every allowed one.
- `regs_asm_check`: at -O2 with GCC 14 and Clang 20, a statically selected write is one
  `mov` to the fixed address, a `clear` one `mov` of the bit, a field `set` a load, the
  mask and or, and a store; through a run-time base, one `mov` at base + offset.
- The mutation specs, each killed by `regs_test` or the refused case they name, are in
  `tests/mutations.json`.
