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
- TX command words in the lease's headroom (or the frame moved up); a transfer of whole
  packets ended with a zero-length packet (USB 2.0 5.8.3), no pad byte (decision 0081's
  revision: the datasheet's text on this could not be read).
- A deadline on each send (`tx_limit`), as `cdc::ecm_device`'s.
- Halted endpoints (bulk IN, bulk OUT, interrupt) cleared with CLEAR_FEATURE(ENDPOINT_HALT)
  and their toggle reset to DATA0.
- `stop()`, a device gone from the bus (`not_connected` from the host: `disconnected()`,
  `gone()`), and `idle()` before a `start()` again.
- Recovery after a USB loss with `cdc::ecm_device`'s interface, so the USB library's
  supervisor (`usb::cdc::supervisor`, `recovery.hpp`) keeps it up behind
  `usb::cdc::hub_path` with `function_finder`: `detach()` (the link down, receives
  `not_connected` until the next start, every transfer canceled and completed, bounded
  by `detach_limit`), `start()` again with the address the device had, and `run()` going
  on across the loss (it reads nothing while the device is down). The Pi 3B's LAN9514
  build uses it (`examples/web-app/rpi_usb.hpp`).
- The internal PHY: 10/100 auto-negotiation, link interrupts on the interrupt endpoint,
  duplex set from what both ends advertise.

Entry points: `is_lan95xx(descriptor)`, `find_function(config)`, `start(device, function,
scratch, stop, mac)`, `run(stop)`, `receive`, `try_transmit` (and `tx_limit`), `stop()`, `idle()`,
`detach(stop, limit)`, `disconnected()` and `gone()`, `mac()`, `link_up()`,
`link_changed()`, `stats()`; `function_finder` (hub_path's).

Untrusted input: the bulk IN transfers (RX status words, lengths) and interrupt reports, fuzzed by `lan95xx_rx_fuzz`
Footprint gate: `lan95xx_footprint`

## Files

- `include/vtr/lan95xx/lan95xx.hpp`: `device`, `device_stats`, `transmit_limit`; includes
  the two below.
- `include/vtr/lan95xx/registers.hpp`: the register requests, registers and bits, PHY
  registers, frame constants, `rx_frame_length`, `full_duplex`.
- `include/vtr/lan95xx/function.hpp`: vendor and product IDs, `function`, `is_lan95xx`,
  `usable`, `find_function`, `function_finder`.
- `tests/sim_lan95xx.hpp`: the function model at the USB transfer interface (registers,
  PHY, framing), with fault switches; it records any request the device would refuse.

## Ownership, cancellation, allocation

As CDC-ECM: a receive lease is the bulk IN transfer's until it completes (a dropped
transfer is submitted again with the same lease); a sent lease belongs to its TX slot
until the controller completes it. Each send has a deadline (`tx_limit`, as CDC-ECM's):
at it the slot's own cancel source cancels the transfer, and the slot and its lease come
back only at the transfer's terminal completion. Cancelling a receive cancels its
transfer. `stop()`
(and a disconnect, and `detach()`) refuses new sends and receives with `closed`
(receives get `not_connected` after a disconnect or a detach, also those it canceled, so
a receive loop retries) and cancels every transfer of the device's (`run()`'s read and
its register requests too); each completes, and returns its
lease, when the host completes it, after which `idle()` is true and `start()` may run
again (it refuses with `invalid_argument` before). `start()` keeps the scratch lease it
is given for the register requests of `run()`. Nothing allocates; the device object
holds `Slots` TX transfers, one halt-clear transfer and a 64-byte interrupt buffer.

## Limits and frames

- Frames of 14 to 1514 bytes (no VLAN tag); a receive lease needs `receive_room()` (1600
  bytes at full speed, 2048 at high speed).
- `Slots` transfers in flight (default 16), else `no_buffer_space`; a frame whose
  transfer is whole packets takes two (its zero-length packet).
- A send waits at most `tx_limit` (`transmit_limit`, 2 s) from `try_transmit` for the
  device to take it, then is canceled (`tx_timeouts`); a device that NAKs its bulk OUT
  for good holds no slot past it.
- Endpoints: bulk IN and OUT of at least 8 bytes, an interrupt endpoint of 4 to 64
  bytes; other functions are not taken.
- Resets: at most `reset_polls` (100) reads 10 ms apart; MII accesses: at most
  `mii_polls` (100) reads of MII_ADDR; every control request under the USB core's
  `request_limit` (5 s).
- Coroutine frames: `start()`, `run()` and `detach()` are tasks; each register access one
  more under them, each PHY access two; `run()` one more per read.
- `run()` reads every `notify_period` (100 ms); after a failed read it waits out the
  period (`io::pause_until`, which always waits: decision 0093), never a spin (P13B-C1).

## Known hazards

- The model and the driver come from the same reading of the datasheets, and QEMU has no
  LAN95xx: nothing independent has run the driver. A board (phase 15) is the check.
- `run()` acts on PHY interrupts only; other INT_STS events (RX FIFO overflow, TX stop)
  are not read or counted.
- RX assumes the device ends a transfer of whole packets with a zero-length packet
  (review P13BS-7, unverified). If it does not, the next frame joins that transfer: the
  first is still delivered and the one that joined it is dropped as trailing bytes, a
  frame lost, never one misframed (`without the device's zero-length packet`).
- TX framing (ZLP, no pad byte) follows the USB rule, not the chip's documentation,
  which could not be read for the revision; a board (phase 15) confirms it.
- A send canceled at its deadline after some of its packets moved leaves the device
  inside a frame whose length the TX command words gave. Whether the device drops it at
  the short packet that ends the next transfer, or takes the next transfer's bytes as the
  rest of that frame (and then misframes), is not documented and not modelled; if it
  misframes, only a restart (`detach()`, `start()`: its Lite Reset) recovers. A send
  the device took nothing of (it NAKed throughout) leaves nothing behind.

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
the request, a device that sends no zero-length packet); TX framing (command words,
headroom or a move, the zero-length packet, which the model requires and refuses extra
bytes past the frame, two slots for it, no room, `no_buffer_space`); the transmit
deadline (sends a device never takes time out and free their slots, one taken in time is
not canceled, one `stop()` cancels is no timeout); link down and up
through PHY interrupts; a failing interrupt endpoint is not a spin; halted bulk IN,
bulk OUT and interrupt endpoints; `stop()`, `idle()` and a second `start()`; a device
gone from the bus; a device gone, detached and started again (its address kept, the link
down and up, a receive loop going on, `run()` reading again); a detach with the
notification read in flight; a notification read that fails at once retried a period
later; endpoint
sizes. The supervisor over this device is tested in the Pi 3B's LAN9514 twin
(`m1_sim_rpi_3b_lan_usb_loss`). `lan95xx_rx_fuzz` sends hostile bulk IN transfers.

The transmit deadline's mutations are in `tests/mutations.json` (`tools/mutate.py
--spec`); one survives by design: not disarming the deadline at completion is
equivalent, as the next `reserve()` re-arms it before the slot's next submit. Mutations (`tools/mutate.py` on `include/vtr/lan95xx/lan95xx.hpp`, each
`[killed]` by `lan95xx_test` with the filter given):
- no zero-length packet after a transfer of whole packets (`ends with a zero-length
  packet`); one slot taken for it (`needs two free slots`);
- the rest of an over-long transfer not discarded (`fills the request`);
- halted endpoints not cleared (`halted bulk IN`, `halted bulk OUT`, `halted interrupt
  endpoint`);
- `stop()` not canceling the transfers, or not the receives; `start()` while transfers
  are out (`stop cancels sends and receives`); a disconnect not noticed (`gone from the
  bus`); an interrupt endpoint over 64 bytes taken (`outside 4 to 64 bytes`);
- the RX status word left in the frame (`without its status word`);
- frames with the error summary bit delivered (`error summary`);
- HW_CFG.MEF and BCE left on (`turns the MAC on`);
- BMSR read once (`BMSR latches low`);
- a failed PHY interrupt not handled again (`failing after a PHY interrupt`);
- full duplex whatever the partner advertises (`half duplex`);
- the notification reader's wait after a failed read made zero (`retried a period
  later`, 2026-12-13);
- recovery (2026-12-13): `detach()` not marking the device
  lost (`detach`); a receive of a detached device answering `closed`, which ends the
  receive loop (`gone and detached`); the supervisor not spawned in the LAN9514 image
  (`m1_sim_rpi_3b_lan_usb_loss`).

## Benchmarks

`lan95xx_bench`: a 1514-byte frame out and one in over the simulated host and model at
512-byte packets (driver plus model, a ceiling). Numbers to be recorded on a quiet machine.
