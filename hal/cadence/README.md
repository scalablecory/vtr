# cadence

Status: experimental (0.1.0). Decisions 0025, 0050.

Drivers for Cadence IP blocks found on Xilinx Zynq UltraScale+ (QEMU `xlnx-zcu102`).
Header-only templates over a `regs::block` bus.

- `vtr/cadence/uart.hpp`: the Cadence UART (`cdns,uart-r1p12`), 8N1, transmit polled,
  receive polled or by its interrupt (`enable_receive_interrupt`: the watermark at one
  character, so a lone byte raises it; the handler is `receive(f)`, which clears the
  status first and then drains, so a character arriving after the drain raises RTRIG
  again whether RTRIG is an event, as UG1085 describes it, or follows the level, as
  QEMU models it; `disable_interrupts`); `init` resets both FIFOs; `uart_baud(clock,
  baud)` picks the baud generator and divider within 3% of the rate asked for (refused
  otherwise).

Example: `examples/uart_example.cpp` (the UART over a register model).

Untrusted input: none (the UART's receive register is a byte; no parser)
Footprint gate: `cadence_footprint`

## Ownership and lifetime
The driver owns no memory: one bus pointer and a dropped-byte counter.

## Bounded waits
`put` waits for room in the transmit FIFO at most `uart_max_polls` reads, then drops the
byte and counts it (`dropped()`); `receive` reads at most `uart_max_polls` characters.

## Known hazards
- RTRIG's behaviour on the silicon (an event, as UG1085 words it, or a level) is not
  settled here: QEMU recomputes it from the level. `receive` is correct under both (the
  model's `event` mode shows the event case); phase 15 checks it on a ZynqMP board.

## Not supported
- The transmit interrupts, the receive timeout (not needed with a watermark of one),
  a byte stream over the UART, flow control, other frame formats.
- The GEM Ethernet controller (`cdns,zynqmp-gem`): a phase 13b item still open.

## Verification
`tests/cadence_test.cpp` against a register model: the baud computation against the
TRM's table, init's register sequence, the bounded transmit wait (a FIFO that never
drains), receive, init's FIFO resets (an earlier stage's characters gone), the receive
interrupt (raised by one character, cleared by `receive`), and with RTRIG modelled as
an event, a character arriving just after the drain left pending, not stranded. On
QEMU: `kernel_validate_zcu102_qemu` (`platforms/aarch64-kernel`) runs its console on
this driver, and `kernel_uart_input_zcu102_qemu` reads a line typed on the host through
the receive interrupt (GIC SPI 21, bound with `bind_irq`). Mutations killed: the
watermark left at its reset value of 32, the status never cleared, the FIFO resets
dropped from `init`, the status cleared after the drain instead of before.

## Benchmarks
`benchmarks/cadence_bench.cpp` (the baud search and a transmit over the model). Not yet
measured: the machine was shared while this landed (load average 60 to 87).
