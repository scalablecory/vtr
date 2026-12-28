---
paths:
  - "hal/**"
---

# Drivers and the hardware layer

`hal/` is the only place besides `platforms/` that may name an OS, device, hypervisor or
firmware API or use inline assembly (enforced: `ci.sh deps`). Its backends and devices are
indexed in `hal/README.md`; a new one gets a row there. Before one is designed, list which
of its parts name no system: they become a portable library, which the sanitizers and the
fuzzers of Linux then reach (`audio-effect` beside `audio-effect-windows`).

## Registers

- Memory-mapped registers are accessed through `vtr::regs` (`libraries/platform/regs`):
  typed registers and fields whose access policy (read-only, write-one-to-clear, ...) is
  checked at compile time. `nvme` and `virtio` predate it and use raw MMIO; a bus device
  (I2C, SPI, USB) has its own register map in the driver.
- Register access ordering is the bus's policy; portable code names no barrier. DMA
  ordering between a descriptor and its doorbell, or a completion and its payload, uses
  `hal/barrier` (`dma_wmb`, `dma_rmb`, `dma_mb`; decision 0095), never a C++ fence: on
  AArch64 a fence is `dmb ish`, which does not order memory for a bus master. Register
  models check a doorbell has a store barrier before it (`VTR_BARRIER_TRACE`).

## Waits and DMA

- A wait on a device register has a bound, and the path taken when the bound expires is
  tested (`CLAUDE.md`, "Failures are not timeouts").
- Record a hardware assumption (DMA coherency, cache maintenance, ordering) in the
  README rather than block on it: phase 15 runs on hardware.
- Before a test is written on a QEMU test device or a KVM emulation, boot a probe image
  against it and read its source: what QEMU or KVM implements is the test's ground truth.
- Code that leaves the guest in a loop (CPUID, MSRs, port I/O) states its count and its
  measured time, as a footprint states its bytes.
- A driver for a bound that expires says what the expiry leaves behind (a slot, a lease,
  shared memory), and a test repeats it more often than there are slots.
- A driver that shares memory with a host or a device gets, beside its named cases, a run
  of random machines from fixed seeds with one invariant: no memory goes back while the
  other side may still write to it.
- For each promise a driver keeps across calls (an unflushed write, a filter, a
  registration), the decision record lists what ends it, each with a test, and the
  simulated device can do each of those things: what the model cannot do, no test or fuzz
  run says anything about.
- Before a driver sends something no known guest sends, read the peer's source or
  specification for its answer, and cite it in the record.

## Over-aligned objects

A coroutine frame is aligned to at most 64 (`coro/frame.hpp`), and Clang and GCC place a
coroutine's locals and by-value parameters there, and Clang also the locals of functions
inlined into it, at any alignment the type asks for: a hypercall input, a page or a DMA
descriptor aligned above 64 can end up misaligned. Where a device or hypervisor needs an
alignment above 64, build the object in a function that is never inlined
(`[[gnu::noinline]]`) or take it from the caller, and assert the address past the
compiler's belief (`checked_address` in `hal/hyperv/include/vtr/hyperv/access.hpp`, through
an empty `asm`; it moves to a shared header with its second user). Never hold such an object
as a coroutine's local or by-value parameter.

## Protocols without a full specification

- Read the vendor's own open driver first, where there is one. A protocol with no
  specification is established from at least two guests and a host where they exist;
  where they differ, the decision record says so and the driver assumes the least.
- Read the commit messages behind the peer's failure handling (`git log -S`, or a search
  for the message's name), not only the code.

## Loops and interrupt handlers

- State shared by a loop and an interrupt handler is checked line by line: the handler
  taken before and after each access, with a test that injects it there.

## Demos that write

- A demo or check that writes to a medium (a disk, a stick, a card) writes only to one
  that carries an explicit mark, never concluding from emptiness alone. The decision is
  a tested function, tested on a medium it must leave alone, and its comment says what
  it cannot see.

## Register models

- A device model used by tests is `<dev>_model` in the component's `tests/` (as
  `hal/rp2350/tests/dma_model.hpp`), or in `include/vtr/<name>/testing/` once a second
  component uses it (`tests.md`).
- A model states, in its header comment, which registers and behaviours it models, which
  it does not, and the datasheet sections it follows.
- A model records breaks of the DMA and memory order from its first version.
- State whose loss is the hazard (a clock, a power domain) is modelled by its effect: the
  source dies, and what hangs on it stands. A flag in its place hides the fault. A reset
  in a model keeps what the data sheet says that it keeps.
- A start-up or a driver that may begin on a chip that is not fresh (a debugger's restart,
  a watchdog's) has a table of all state that the weakest reset leaves, written with its
  design: what does the program use later, and what does the start-up use on its way? A
  row "written by us" names its test (`platforms/rp2350-pico2/tests/README.md`).
- Code that must work while everything else fails (a panic's text, a safe state) has this
  list before its code: (1) every entrance: a failed check, `std::terminate`, a failed
  task, a fault, a full stack, `abort`, a return; (2) the state at each: before the
  variables have values, inside a handler, in the middle of this code, a second time; (3)
  each thing it leans on, dead: the clock, the memory, the stack, who takes the text; (4)
  the harm first: the pins, then the text; (5) every witness a second and a minute later,
  who watches as well as who comes after a restart or two; (6) a cut at any instruction,
  and what the next program finds; (7) of a chain of ends the first is kept; (8) one test
  runs the real handler to its last loop: an exit of the test board that comes earlier
  hides what is behind it.
- A driver written without its chip has a table of assumptions before any code: what it
  needs and the data sheet does not say, the source (somebody's measurement, searched
  for), what breaks if it is wrong, how the driver would notice. The model has a knob for
  each row.
- A constant of the data sheet that driver and model share stands as a literal in the
  test: otherwise both are wrong together.
- Around each hand-over between processor and device the tests sweep every single cycle
  over about a hundred, not big steps over a long time.
- What judges a driver (an ear, a host) is tried first on wires that the test moves by
  hand, with faults planted. And a whole program is run with each part failing for good.
