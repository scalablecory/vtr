# arm

Status: experimental (0.1.0). Decisions 0025, 0036, 0059.

Arm IP blocks that Arm boards share, whatever the CPU around them: the GICv2 (GIC-400)
and its v2m MSI frame, and the PL011 UART. Header-only templates over a `regs::block`
bus: `regs::mmio_bus` on a board, `regs::sim_space` in the tests. Every address,
interrupt and clock comes from the device tree; nothing here knows a board. The machine
code that runs them (vectors, the cores, the doorbell) is `hal/aarch64`'s; the boards
are `platforms/aarch64-uefi` (QEMU virt) and `platforms/aarch64-kernel` (raspi3b,
raspi4b, virt, xlnx-zcu102).

- `vtr/arm/gicv2.hpp` (`vtr::arm::gic`): `gicv2<D, C>`, the distributor and CPU
  interface (IHI 0048B): `init` masks and routes every SPI, `init_cpu` brings up one
  core's interface, `enable`/`disable`/`set_edge`/`route`/`set_pending`, `acknowledge`
  and `end`; `take_pending` sorts what one interrupt entry finds (the timer PPI, the
  core's own lines, foreign SPIs, and through `on_other` the SGIs and wired SPIs the
  caller claims) and ends each whole IAR value. SGIs: `send_sgi(id, targets)` and
  `send_sgi_self(id)` (TargetListFilter 2, which also works on a uniprocessor GIC whose
  ITARGETSRs read zero). `decode_spi(type, number, flags)` turns the binding's
  three-cell specifier into an interrupt ID and trigger (`<0 121 4>` is SPI 153, level).
  `msi_frame::probe(bus)`: the v2m MSI frame's SPI range (`MSI_TYPER`), frames outside
  the SPIs refused.
- `vtr/arm/pl011.hpp` (`vtr::arm::pl011`): `uart<B>` (DDI 0183). As a console: `init`,
  `put` (a full FIFO is polled `max_polls` times, then the byte is dropped and counted).
  Interrupt-driven: `open(clock_hz, baud, loopback)` programs the line with the UART
  disabled (`baud_divisor`: the integer and 1/64 fractional divisor, refused past 3%
  error or outside 1 to 65535; clock 0 keeps the firmware's rate), FIFOs on, receive at
  half full, then unmasks the receive, timeout and error interrupts. `service(in, out)`
  reads at most `max_service_bytes` characters: data to `in.put`, a BREAK to
  `in.mark_break` in its place, framing and parity errors dropped and counted, overruns
  counted; without room it masks the receive interrupts until `room_again`. It clears
  the receive interrupts before draining, not after: QEMU raises RX only on a character
  into an empty FIFO, so one arriving after the drain's last look would lose its
  interrupt. Characters left in the FIFO (`events::rx_left`, or after `room_again`) may
  raise nothing, so the caller polls again (the port kicks). `send(out)`
  fills the transmit FIFO and keeps the transmit interrupt only while more waits (the
  PL011 raises it on the FIFO crossing its level, never over an untouched empty FIFO, so
  a transmission starts with a write); the masks are kept from `open` to `close`, also
  when a full ring with nothing to send leaves none unmasked. `set_break`, `drained`,
  `close`.
- `vtr/arm/pl011_stream.hpp`: `port<B, Clock, RxBytes, TxBytes>`, the UART with a receive
  and a transmit ring, run by `poll()` from the UART's interrupt (or a kick: `set_kick`
  names the function that raises the poller's line). `connect()` hands out a `stream`,
  an `io::byte_stream`: `read` completes with the bytes in the ring, or 0 (end of file)
  after a received BREAK; `write` copies into the ring; `shutdown_write` sends a BREAK
  once the transmitter has drained; `close` too. The BREAK is taken in steps at polls
  (drained, held two character times, released), each poll kicking the poller while one
  is pending: nothing waits on the clock. One read and one write at a time (a
  second is `no_buffer_space`); a canceled operation is completed from `poll`, after the
  kick. Bytes after the BREAK are dropped and counted (`port_counters::after_eof`) until
  the next `connect`.

Example: `examples/arm_example.cpp` (a PL011 line and an SGI over the models).

Untrusted input: the bytes and line conditions arriving at the PL011 (`port::poll`), fuzzed by `arm_pl011_fuzz`
Footprint gate: `arm_footprint`, `a64_footprint`, `kernel_footprint`

## Ownership and lifetime
The drivers own no memory beyond their counters. A `port` owns its two rings and holds
at most one read and one write awaiter; the awaiter (in the caller's frame) owns the
lease until the operation completes, and a canceled or closed operation hands the lease
back unchanged. `stream` is a handle: moving it leaves the source closed; closing it
does not stop the port (`stop` does, and fails what waits with `closed`).

## Bounded waits
The console's transmit wait (`max_polls`), the busy wait in `open` before the line is
reprogrammed (`max_polls`), `service`'s receive and transmit loops
(`max_service_bytes`). The BREAK does not wait: a transmitter still busy when it is due
is counted once in `drain_waits` and looked at again at the next poll (kicked).

## Known hazards
- The console (`hal/aarch64` `console_init`) and a `port` on the same PL011 both write
  DR with no arbitration: a `print` from another core, or a panic, while a stream runs
  puts its bytes into the stream (into the port's own receive ring in loopback). A
  composition that runs a stream on the console UART prints nothing meanwhile (as
  `platforms/aarch64-kernel/demo/uart_demo.cpp` does); a panic's text is let through
  on purpose.

## Allocation
None. A `port` is its rings (512 bytes each by default) plus a few words.

## Not supported
- The PL011's DMA (`partial: no DMA`): QEMU models no DMA controller wired to the PL011
  (neither the PL080 on virt nor the BCM2711 DMA's UART requests), so it could not be
  verified; the interrupt path moves a byte per register access.
- Modem lines (RTS/CTS flow control, DTR, DSR, DCD, RI) and IrDA; 9-bit and 5 to 7-bit
  characters, parity and two stop bits (`open` is 8N1).
- GICv3 and the ITS; GICv2's security extensions (group 0/1 split), priorities other
  than the default, and the virtualization extensions.

## Verification
`tests/arm_test.cpp` against register models: the GIC distributor and CPU interface
(SGIR, IAR with the SGI source, EOIR, per-CPU banked registers) and `tests/pl011_model.hpp`,
a PL011 written from DDI 0183 (FIFOs and their levels, RIS/MIS/ICR, the flags, BREAK and
error flags in DR, overrun latching, loopback, a peer model joined by a line with
flow control) that counts misuse (a write to a full FIFO, a read of an empty one, the
line reprogrammed while enabled). Two ports joined back to back pass the shared byte
stream contract (`io::testing::stream_case_names`, BREAK as end of stream), with no
misuse and no errors, also polled only when an interrupt fires, with the model's level
receive interrupt and with QEMU's edge one (`edge_rx`). Booted (`platforms/aarch64-kernel`, QEMU 11.1.4, TCG):
`kernel_uart_{raspi3b,raspi4b,virt}_qemu` (64 rounds of 16 bytes in loopback through the
receive interrupt, then the BREAK read as end of file; on raspi4b and virt the
interrupt is a GIC SPI bound with `bind_irq`, on raspi3b a BCM2835 line),
`kernel_uart_input_{raspi3b,raspi4b,virt,zcu102}_qemu` (a line typed on the host, read
through the receive interrupt; the Cadence UART's on xlnx-zcu102),
`kernel_uart_bulk_{raspi3b,raspi4b,virt}_qemu` (a 600-byte burst fills the 512-byte
receive ring unread, 2000 bytes then go out by the transmit interrupt, and the burst
is read to its end), the SGI doorbell
(`kernel_doorbell_*_qemu`, `a64_smp_doorbell_qemu`).

Mutations killed (`tools/mutate.py`): the self SGI sent through the target list (zero on
a uniprocessor GIC); an SPI number not offset by 32; the baud divisor truncated instead
of rounded; receive interrupts left on with no room; framing errors delivered as data;
a received BREAK not ending the stream; the transmit interrupt left on with nothing to
send; an unbounded receive loop; the BREAK sent before the transmitter drained; a
canceled read never waking the poller; bytes after the BREAK delivered. On QEMU: a bound
SPI never enabled at the distributor (`kernel_uart_raspi4b_qemu`), a level SPI never
unmasked after it fired (`kernel_uart_input_zcu102_qemu`).

## Benchmarks
`benchmarks/arm_bench.cpp` times the GIC's `take_pending` of one SPI, `send_sgi` and the
PL011's `put` over the models. Not yet measured: the machine was shared and loaded while this landed;
numbers go here at the first quiet run.
