# lan95xx

Status: experimental (0.1.0). Decision 0081.

A driver for the SMSC (Microchip) LAN95xx USB 2.0 Ethernet controllers: the LAN9500 and
LAN9500A, and the Ethernet function of the LAN9512/LAN9514 on the Raspberry Pi 1 B+, 2 B
and 3 B. `lan95xx::device<Host, Timers>` is an `io::packet_device` over any
`usb::host_controller` (`libraries/platform/usb`), so the network stack runs over it as
over CDC-ECM. It does not drive the LAN78xx (Pi 3B+) and uses none of the chip's offloads.

- Recognising the function: vendor and product, one interface with bulk IN, bulk OUT
  and interrupt IN.
- Register access by vendor control requests; Lite Reset and PHY reset with bounded
  polls; the MAC address given (the Pi firmware's) or the EEPROM's.
- One frame per bulk IN transfer, delivered in place without its status word and FCS;
  every malformed transfer dropped and counted.
- TX command words in the lease's headroom (or the frame moved up); a pad byte for a
  transfer of whole packets.
- The internal PHY: 10/100 auto-negotiation, link interrupts on the interrupt endpoint,
  duplex set from what both ends advertise.

Entry points: `is_lan95xx(descriptor)`, `find_function(config)`, `start(device, function,
scratch, stop, mac)`, `run(stop)`, `receive`, `try_transmit`, `mac()`, `link_up()`,
`link_changed()`, `stats()`.

Untrusted input: the bulk IN transfers (RX status words, lengths) and interrupt reports, fuzzed by `lan95xx_rx_fuzz`
Footprint gate: `lan95xx_footprint`

## Files

- `include/vtr/lan95xx/lan95xx.hpp`: vendor and product IDs, registers and bits, PHY
  registers, `rx_frame_length`, `full_duplex`, `find_function`, `device`,
  `device_stats`.
- `tests/sim_lan95xx.hpp`: the function model at the USB transfer interface (registers,
  PHY, framing), with fault switches; it records any request the device would refuse.

## Ownership, cancellation, allocation

As CDC-ECM: a receive lease is the bulk IN transfer's until it completes (a dropped
transfer is submitted again with the same lease); a sent lease belongs to its TX slot
until the controller completes it. Cancelling a receive cancels its transfer. `start()`
keeps the scratch lease it is given for the register requests of `run()`. Nothing
allocates; the device object holds `Slots` TX transfers and a 64-byte interrupt buffer.

## Limits and frames

- Frames of 14 to 1514 bytes (no VLAN tag); a receive lease needs `receive_room()` (1600
  bytes at full speed, 2048 at high speed).
- `Slots` frames in flight (default 16), else `no_buffer_space`.
- Resets: at most `reset_polls` (100) reads 10 ms apart; MII accesses: at most
  `mii_polls` (100) reads of MII_ADDR; every control request under the USB core's
  `request_limit` (5 s).
- Coroutine frames: `start()` and `run()` are tasks; each register access one more under
  them, each PHY access two.

## Known hazards

- The model and the driver come from the same reading of the datasheets, and QEMU has no
  LAN95xx: nothing independent has run the driver. A board (phase 15) is the check.
- `run()` acts on PHY interrupts only; other INT_STS events (RX FIFO overflow, TX stop)
  are not read or counted.

## Not supported

Multiple frames per transfer (MEF) and burst cap, checksum offload, VLAN tags and
filtering, the multicast hash filter (all multicast is passed), promiscuous mode, flow
control (pause frames), EEPROM programming, Wake-on-LAN and USB suspend, the LAN78xx.

## Verification

`lan95xx_test` (linux-gcc, linux-clang, linux-asan) over the simulated host and the
function model: finding the function, bring-up and the registers it leaves, the MAC
address given or from the EEPROM or neither, a reset and an MII access that never
finish, short register reads, stalled register requests, half duplex, no cable; the
packet contract at 64- and 512-byte packets; RX framing (FCS and status trimmed, error
summary, runts, lengths the transfer does not hold, trailing bytes, transfers that fill
the request); TX framing (command words, headroom or a move, the pad byte, no room,
`no_buffer_space`); link down and up through PHY interrupts; a failing interrupt
endpoint is not a spin. `lan95xx_rx_fuzz` sends hostile bulk IN transfers.

Mutations (`tools/mutate.py` on `include/vtr/lan95xx/lan95xx.hpp`, each `[killed]` by
`lan95xx_test` with the filter given):
- no pad byte for a transfer of whole packets (`pad byte`);
- the RX status word left in the frame (`without its status word`);
- frames with the error summary bit delivered (`error summary`);
- HW_CFG.MEF and BCE left on (`turns the MAC on`);
- BMSR read once (`BMSR latches low`);
- a failed PHY interrupt not handled again (`failing after a PHY interrupt`);
- full duplex whatever the partner advertises (`half duplex`).

## Benchmarks

`lan95xx_bench`: a 1514-byte frame out and one in over the simulated host and model at
512-byte packets (driver plus model, a ceiling). Numbers to be recorded on a quiet machine.
