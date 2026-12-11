# cadence

Status: experimental (0.1.0). Decisions 0025, 0050.

Drivers for Cadence IP blocks found on Xilinx Zynq UltraScale+ (QEMU `xlnx-zcu102`).
Header-only templates over a `regs::block` bus.

- `vtr/cadence/uart.hpp`: the Cadence UART (`cdns,uart-r1p12`), polled 8N1;
  `uart_baud(clock, baud)` picks the baud generator and divider within 3% of the rate
  asked for (refused otherwise).

Example: `examples/uart_example.cpp` (the UART over a register model).

Untrusted input: none (the UART's receive register is a byte; no parser)
Footprint gate: `cadence_footprint`

## Ownership and lifetime
The driver owns no memory: one bus pointer and a dropped-byte counter.

## Bounded waits
`put` waits for room in the transmit FIFO at most `uart_max_polls` reads, then drops the
byte and counts it (`dropped()`).

## Not supported
- Interrupts, the receive timeout, flow control, other frame formats.
- The GEM Ethernet controller (`cdns,zynqmp-gem`): a phase 13b item still open.

## Verification
`tests/cadence_test.cpp` against a register model: the baud computation against the
TRM's table, init's register sequence, the bounded transmit wait (a FIFO that never
drains), receive. On QEMU: `kernel_validate_zcu102_qemu` (`platforms/aarch64-kernel`)
runs its console on this driver.

## Benchmarks
`benchmarks/cadence_bench.cpp` (the baud search and a transmit over the model). Not yet
measured: the machine was shared while this landed (load average 60 to 87).
