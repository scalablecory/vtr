# arm

Status: experimental (0.1.0). Decisions 0025, 0036, 0059.
Names: target `vtr::arm`, include `<vtr/arm/...>`, namespace `vtr::arm`.

Arm IP blocks that Arm boards share, whatever the CPU around them: the GICv2 (GIC-400)
and its v2m MSI frame, the PL011 UART and the PL031 RTC's counter. Header-only templates
over a `regs::block` bus: `regs::mmio_bus` on a board, `regs::sim_space` in the tests.
Every address, interrupt and clock comes from the device tree; nothing here knows a board.
The machine code that runs them (vectors, the cores, the doorbell) is `hal/aarch64`'s; the
boards are `platforms/aarch64-uefi` (QEMU virt) and `platforms/aarch64-kernel` (raspi3b,
raspi4b, virt, xlnx-zcu102). [USAGE.md](USAGE.md) shows it in use.

- The GICv2 distributor and CPU interface (IHI 0048B): SPIs masked and routed, per-core
  interfaces, SGIs (also to this core alone on a uniprocessor GIC), the device tree's
  three-cell specifier decoded, and one interrupt entry's IARs sorted and ended.
- The v2m MSI frame's SPI range, frames outside the SPIs refused.
- The PL011 (DDI 0183) as a polled console (with `put_some`, the bytes the transmit FIFO
  takes now, for a writer that must not wait), and interrupt-driven with a rounded baud
  divisor, bounded service, and receive interrupts masked while the caller has no room.
- The PL011 as an `io::byte_stream`: receive and transmit rings run from the UART's
  interrupt, a BREAK as the end of the stream both ways, no wait on the clock.

API: `vtr/arm/gicv2.hpp` (`gicv2`, `take_pending`, `decode_spi`, `msi_frame`),
`vtr/arm/pl011.hpp` (`uart`, `baud_divisor`), `vtr/arm/pl011_stream.hpp` (`port`, its
`stream`), `vtr/arm/pl031.hpp` (`read_seconds`: the PL031 RTC's count, read only, or why
not: another part, a stopped counter); each header's comments are the contract.

Examples: `examples/arm_scanner.cpp` (a barcode scanner on a PL011, over its model),
`examples/arm_scanner_virt.cpp` (the same on QEMU's `virt`, by interrupt; booted by
`kernel_guides_virt_qemu`), `examples/arm_queue.cpp` (one `read` that brings two codes)
and `examples/arm_silence.cpp` (a `read` with a time limit).

Untrusted input: bytes and line conditions at the PL011, fuzzed by `arm_pl011_fuzz`.
Footprint gate: `arm_footprint`, `a64_footprint`, `kernel_footprint`.

## Files
- `include/vtr/arm/gicv2.hpp`: the GICv2 distributor and CPU interface, SGIs,
  `take_pending`, `decode_spi`, and the v2m MSI frame (`msi_frame`).
- `include/vtr/arm/pl011.hpp`: the PL011's registers, `baud_divisor`, and `uart` (the
  polled console, `put_some`, and the interrupt-driven port's register work).
- `include/vtr/arm/pl011_stream.hpp`: `port` and its `stream`, the PL011 as an
  `io::byte_stream`; its last template argument is the device that moves the bytes.
- `include/vtr/arm/pl011_receiver.hpp`: `receiver`, the PL011 for `serial::port`, which
  gives a program whole lines.
- `include/vtr/arm/pl031.hpp`: the PL031 RTC's count (`read_seconds`).
- `include/vtr/arm/testing/pl011_model.hpp`: the PL011 register model, for this
  component's tests and those of the drivers built on it.

## Ownership, cancellation, allocation
Nothing allocates. The drivers own no memory beyond their counters. A `port` owns its two
rings (512 bytes each by default) and holds at most one read and one write awaiter; the
awaiter (in the caller's frame) owns the lease until the operation completes, and a
canceled or closed operation hands the lease back unchanged. `stream` is a handle: moving
it leaves the source closed; closing it does not stop the port (`stop` does, and what
waits throws `state_conflict` (`closed`)). A port has one stream: `connect` makes a new
one, closes the last one's handle, open or not, and ends what waits on it at the next
poll.

### Errors
The PL011 stream is a converted stream (decision 0096): a read or write on a closed
handle, one waiting when the handle closes or the port stops, and a write after
`shutdown_write` throw `state_conflict` (`closed`); a read into a lease with no spare
room throws `invalid_argument`; `shutdown_write` on a closed handle throws
`state_conflict` (`closed`). The lease goes back while the failure is thrown, and the
port is left as it was. Values: the byte count, 0 at the BREAK, `canceled`, and
`no_buffer_space` when another read or write already waits. The line's framing, parity
and overrun errors are counted, never thrown (line-rate input, item 4.3).

## Limits and frames
`put`'s wait for room (`max_polls`, for each character; `room` and `send` do not wait, and
the console has a bound of its own over them, `machine::serial_line`), the busy wait in
`open` before the line is reprogrammed (`max_polls`), `service`'s receive and transmit
loops (`max_service_bytes`). The BREAK does not wait: a transmitter still busy when it is
due is counted once in `drain_waits` and looked at again at the next poll (kicked).

## Known hazards
- The console (`hal/aarch64` `console_init`) and a `port` on the same PL011 both write
  DR with no arbitration: a `print` from another core, or a panic, while a stream runs
  puts its bytes into the stream (into the port's own receive ring in loopback). A
  composition that runs a stream on the console UART prints nothing meanwhile (as
  `platforms/aarch64-kernel/demo/uart_demo.cpp` does); a panic's text is let through
  on purpose.
- **What arrives before `open` may be lost.** With the FIFOs off, `open` drops the one
  character that waits: QEMU's PL011 takes no more until DR is read, and would stop for
  good. A real one has nobody who waits for that read, so it only loses what comes too
  fast. With the FIFOs on, what waits is kept, and raises no interrupt that `open` leaves
  standing; `connect` kicks the poller for it (`uart` alone: call `service` once).

## Not supported
- The PL011's DMA: this component moves a byte per register access. `port` takes a device
  that uses DMA as its last template argument; `hal/bcm2835`'s `pl011_dma.hpp` is the one
  for the Raspberry Pi's engine (tested on register models: QEMU wires no DMA controller
  to its PL011).
- Modem lines (RTS/CTS flow control, DTR, DSR, DCD, RI) and IrDA; 9-bit and 5 to 7-bit
  characters, parity and two stop bits (`open` is 8N1).
- GICv3 and the ITS; GICv2's security extensions (group 0/1 split), priorities other
  than the default, and the virtualization extensions.

## Verification
- `arm_test` drives the GIC and PL011 against register models (the PL011's written from
  DDI 0183, counting misuse); two ports back to back pass the shared byte
  stream contract, BREAK as end of stream, with level and edge receive interrupts; the
  console's `put_some` fills the transmit FIFO and takes nothing while it is full;
  characters typed before `open` do not stop the port, `connect` over an open stream
  gives an open one, and an overrun counts once.
- `arm_pl011_receiver_test` (6 cases): the contracts of `serial-port`'s receivers and
  senders, with level and edge interrupts, an old overrun, and lines through a port.
- `arm_pl031_test`: the PL031's count read with no write, a stopped counter and another
  part refused; booted on `qemu-aarch64` by `hello_web_qemu` (the clock seeded from it).
- Booted on `qemu-aarch64-kernel`: loopback, typed input and bulk transfers through the
  receive and transmit interrupts on raspi3b, raspi4b, virt and xlnx-zcu102
  (`kernel_uart_*_qemu`), and the SGI doorbell (`kernel_doorbell_*_qemu`,
  `a64_smp_doorbell_qemu`).
- Per-test evidence is in `tests/README.md`; the mutation specs, two of them QEMU runs,
  are in `tests/mutations.json`.

## Benchmarks
`benchmarks/arm_bench.cpp` times the GIC's `take_pending` of one SPI, `send_sgi` and the
PL011's `put` over the models. Not yet measured: the machine was shared and loaded while
this landed; numbers go here at the first quiet run.
