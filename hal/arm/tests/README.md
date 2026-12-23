# arm tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/arm/tests/mutations.json`); the two QEMU
ones run through `cmd` on the `qemu-aarch64-kernel` preset.

## arm_test

`tests/arm_test.cpp` against register models: the GIC distributor and CPU interface
(SGIR, IAR with the SGI source, EOIR, per-CPU banked registers) and
`vtr/arm/testing/pl011_model.hpp`, a PL011 written from DDI 0183 (FIFOs and their levels,
RIS/MIS/ICR, the flags, BREAK and error flags in DR, overrun latching, loopback, a peer
model joined by a line with flow control) that counts misuse (a write to a full FIFO, a
read of an empty one, the line reprogrammed while enabled).

Two ports joined back to back pass the shared byte stream contract
(`io::testing::stream_case_names`, BREAK as end of stream), with no misuse and no
errors, also polled only when an interrupt fires, with the model's level receive
interrupt and with QEMU's edge one (`edge_rx`).

The console's `put_some` fills the model's 32-entry transmit FIFO, takes nothing while it
is full, one byte once a character has left, with no write to a full FIFO.

## Boots (platforms/aarch64-kernel, QEMU 11.1.4, TCG)

- `kernel_uart_{raspi3b,raspi4b,virt}_qemu`: 64 rounds of 16 bytes in loopback through
  the receive interrupt, then the BREAK read as end of file; on raspi4b and virt the
  interrupt is a GIC SPI bound with `bind_irq`, on raspi3b a BCM2835 line.
- `kernel_uart_input_{raspi3b,raspi4b,virt,zcu102}_qemu`: a line typed on the host, read
  through the receive interrupt; the Cadence UART's on xlnx-zcu102.
- `kernel_uart_bulk_{raspi3b,raspi4b,virt}_qemu`: a 600-byte burst fills the 512-byte
  receive ring unread, 2000 bytes then go out by the transmit interrupt, and the burst
  is read to its end.
- The SGI doorbell: `kernel_doorbell_*_qemu`, `a64_smp_doorbell_qemu`.
