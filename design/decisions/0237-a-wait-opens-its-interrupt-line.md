# 0237: A wait that goes to sleep opens its interrupt line

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 14)
- Governs: `hal/aarch64/`, `hal/arm/`, `hal/cortex_m/`, `hal/dwc2/`, `hal/riscv/`,
  `libraries/io/executor/`, `libraries/io/executor/include/vtr/exec/interrupt.hpp`,
  `libraries/io/executor/tests/`, `platforms/aarch64-kernel/`, `platforms/mps2-an505/`,
  `platforms/riscv32-virt/`

## Context

On `cortex_m`, `riscv`'s PLIC, `aarch64`'s level-sensitive SPIs and the Raspberry Pi's
controller, the interrupt handler shuts the line that it takes, because the device holds it
until a coroutine serves it. The program then had to open the line itself, by `enable_line`,
`rearm_spi` or `rearm_irq`. A program that forgot the call compiled, served one interrupt
and never got another, with no word. `x86_64` and MSIs shut nothing.

The wish is Claude's, from the friction of writing `cortex_m`'s usage guide. The owner has
not asked for it.

Three records bear on this. Decision 0016 (the interrupt handoff: `raise` only sets a bit,
tasks wait on lines) holds unchanged. Decisions 0050 (the kernel platform unmasks a line by
`rearm_irq` after its driver acknowledged the device) and 0059 (`bind_irq` and `rearm_irq`
over the GIC and the Pi's controller) are amended: the call stays, but a driver that waits
no longer makes it.

## Alternatives

- **A function pointer in the source, set with the sink.** A word and a branch in every
  image, x86-64's included.
- **A derived class whose `wait` hides the base's.** A function that takes
  `exec::interrupt_source&` compiles and never opens the line: the same silence.
- **A weak function that a machine replaces.** A call in every image, and which one is
  linked depends on the order of the archives.
- **Leave it to the guides.** They said it, and it stays a call that is easy to forget.

## Decision

- **1. The rule**: `co_await source.wait(line)` that goes to sleep opens the line, as the
  last step, when its waiter is in place. It says that all the last interrupt brought is
  served. A wait that completes at once, or is canceled before it sleeps, opens nothing: the
  interrupt that it reports is not served yet.
- **2. The gate**: `exec::basic_interrupt_source<Gate>` calls the static `Gate::open(line)`.
  `executor` knows nothing else about a machine. `exec::interrupt_source` is a class of its
  own over an empty gate. What a handler needs, whatever the gate, is `exec::interrupt_sink`.
- **3. It cannot be forgotten**: what makes a line one that is shut takes a source that opens
  it, so `exec::interrupt_source` does not compile there. That is `set_interrupt_sink` on
  `cortex_m`, `plic::setup` on `riscv`, `bind_level_spi` on `aarch64`, and `bind_irq` and
  `pci_bind_intx` on the kernel platform. Edge lines, MSIs and software lines are never shut
  and take either source.
- **4. Raised and not yet polled**: a wait sees only what a poll claimed, so one that begins
  in between opens the line although that interrupt is not served. A device that still holds
  the line interrupts once more, and the task wakes once. Nothing is lost.
- **5. A driver that serves nothing**: its waits all end at once. The other tasks run, and
  the core never sleeps. Under `VTR_DEBUG_CHECKS` a line whose waits slept 100,000 times,
  with no poll in between that found it quiet, panics with its number. An ordinary build has
  neither the check nor its field.
- **6. A device that will not let go**: the driver sleeps before it waits. The line is shut
  until the wait, so there is one interrupt for each sleep. One that gives up does not wait
  again.
- **7. The explicit calls stay**, for a program that serves the device from its run loop and
  never waits. Two openings for one interrupt are harmless.

## Consequences

- A driver may not count interrupts as events: item 4, and `cortex_m`'s interrupt that a line
  held past the handler leaves behind, bring some with nothing to serve. That was so before.
- A line is shut from its interrupt to the next sleeping wait, however late that comes, and
  another device on the same line is silent as long. One that still holds the line then
  interrupts at once; pulses in between come as one.
- A function that takes `exec::interrupt_source&` does not take these machines' sources. One
  for several machines is a template on the source's type.
- The limit of item 5 is a guess: far above a burst, and a fraction of a second for a loop
  that does nothing else. A device that is served and raises its line at every poll for so
  long panics too, in a checked build.
- The PLIC gets a completion at the first wait, for a source that nobody claimed. By its
  specification (1.0.0, "Interrupt Completion") the PLIC does not compare a completion's ID
  with the last claim's, and it silently ignores a completion for a source that is not
  enabled for the target. Ours is enabled, since `setup`, so the gateway gets the message.
  What a gateway does with one for a request that nobody claimed, the specification does not
  say. Our reading: a source that is still asserted may be forwarded once more, and since at
  most one request for each source is pending ("Interrupt Gateways"), that brings one
  interrupt with nothing to serve at most. QEMU's model takes it; only a board shows the
  rest.

## Evidence

- `footprint.py diff` against the merge base: `hello_minimal` and `hello_web` (kvm-x86_64)
  and `rv_constrained_demo` (qemu-riscv32, no PLIC linked) +0 in every section. Programs
  whose waits open lines: `rv_plic_demo` +4 of `.text` and +16 of `.rodata`,
  `web_app_kernel` +0, `web_app_rpi_3b` +56 of `.rodata` (longer names in the image's name
  table). `cm_constrained_demo`'s coroutine that waits is 8 bytes larger.
- `executor_interrupt_gate_test` and `executor_interrupt_spin_test` hold items 1, 4, 5 and
  6 on the host; `cm_held_line_qemu`, `rv_plic_qemu`, `kernel_bcm_raspi3b_qemu` (the Pi's
  controller) and `kernel_level_spi_virt_qemu` (a level SPI) boot the gates, and each fails
  when its gate opens nothing.
