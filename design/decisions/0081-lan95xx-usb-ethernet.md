# 0081: The LAN95xx USB Ethernet driver: a vendor-protocol packet device in `hal/`, one frame per transfer

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-12
- Phase: 13b
- Governs: `hal/lan95xx/`

## Context
The Raspberry Pi 3B's Ethernet is the LAN9514's: a USB 2.0 hub with a LAN95xx Ethernet
function (0424:EC00) on its first port. The function is not CDC-ECM; it speaks
SMSC's vendor protocol (registers behind vendor control requests, its own framing on the
bulk endpoints, an internal PHY behind MII registers). Phase 13b lists it "against a
simulated device at the USB transfer interface, written from Microchip's datasheet and
databook". QEMU 11.1.4 models no LAN95xx, so the model is the only executable check until
a board (phase 15). Constraints: decision 0070 (class drivers over the USB core's
`host_controller` concept), the `io::packet_device` contract, pay-for-use, freestanding
profiles, and the fuzzing rule (the bulk IN stream is device input).

Read for this record: the LAN9500/LAN9500A datasheet (vendor requests, the system and MAC
control registers, RX status and TX command formats, the PHY's registers) and the
LAN9512/LAN9514 datasheet (the same function behind a hub; product ID EC00). No driver
code taken.

## Alternatives
Where the driver lives:
1. **In `libraries/platform/usb` with the CDC classes.** It names one vendor's device:
   decision 0025 puts device-specific drivers in `hal/`.
2. **`hal/lan95xx`**, a `driver` component over `usb::host_controller`, like `hal/dwc2`
   but above the USB core instead of below it.

Receive framing:
1. **Multiple frames per transfer (HW_CFG.MEF, burst cap)**, as Linux runs it at high
   load: fewer transfers, but a frame must be copied out of a shared transfer buffer, or
   the receive lease handed back holding several frames, which the packet contract does
   not allow.
2. **One frame per transfer (MEF and BCE off)**: the transfer's lease is the frame's
   (status word and FCS trimmed in place), no copy, the same shape as CDC-ECM.

Transmit: a zero-length packet after a transfer of whole packets, or a pad byte the
device ignores (the TX command words carry the length). The pad keeps one transfer per
frame and one slot per frame.

### Revision 2026-12-12: the TX pad byte withdrawn (review P13BS-5)
The first version chose the pad byte. The adversarial review
(`plan/reviews/2026-12-12-p13b-sd-lan95xx.md`, P13BS-5) found no text read for this record
that says the device drops bytes past the buffer TX Command A describes at the end of a
USB transfer; the TX path is described as a stream of command words and buffers, so a
byte past a buffer may as well be read as the start of the next TX Command A, misframing
every frame after it. The model accepted up to 3 trailing bytes because it was written
from the same reading as the driver, so the test proved nothing.

An attempt to settle it from Microchip's public documents (the LAN950x data sheet
DS00001875D, the LAN950x Databook rev. 1.2, the LAN9514 data sheet DS00002306A) failed:
microchip.com refused the downloads (HTTP 403) and the mirrors were not fetched, so no
section can be cited here for either reading. With the datasheet unread on this point,
the driver uses the one framing that does not depend on it: USB 2.0 5.8.3 ends a bulk
transfer at a short packet, so a transfer of whole packets ends with a zero-length
packet, and the transfer is exactly the two command words and the frame. This is also
how the CDC-ECM driver frames (decision 0070). It costs a second slot for those frames
(one frame in `max_packet` sizes; `tx_zero_length` counts them).

The model no longer encodes the driver's assumption: a bulk OUT transfer ends where USB
ends it (a short or zero-length packet), and any byte past the buffer TX Command A
describes is a violation, whatever the device would do with it. A pad byte, or a missing
zero-length packet (the next frame then runs on into the same transfer), both fail
`lan95xx_test`.

Receive has the mirror question (P13BS-7): with MEF off a frame whose status, data, FCS
and padding fill whole packets needs the device's zero-length packet to end the
transfer. The driver does not depend on it for correctness: without one the next frame
joins the transfer, the first frame is delivered and the joined bytes are counted
(`rx_trailing`) and dropped, so a frame is lost, never misframed (`lan95xx_test`
"without the device's zero-length packet ..."). Whether the device sends one is to be
checked against the databook or on a board (phase 15).

## Decision
- `hal/lan95xx` (`vtr::lan95xx`, driver, header-only): `lan95xx::device<H, T, Slots>`,
  an `io::packet_device`; `is_lan95xx` and `find_function` to recognise the function;
  `start()` resets the chip and PHY (bounded polls), sets the address (given, as the Pi
  firmware's device tree gives it, else the EEPROM's), one frame per transfer, MAC and
  PHY on; `run()` reads the interrupt endpoint and follows the PHY's link interrupts.
- One frame per bulk IN transfer; a zero-length packet after a bulk OUT transfer of
  whole packets (revised above: no pad byte).
- Halted endpoints are cleared (CLEAR_FEATURE(ENDPOINT_HALT), toggle to DATA0) as the
  CDC-ECM driver does; `stop()` and a disconnect (not_connected) cancel the device's
  transfers, and `idle()` says when the host has given everything back.
- No checksum offload, no VLAN filtering, no multicast hash (all multicast is passed),
  no Wake-on-LAN or suspend.
- A function model (`vtr/lan95xx/testing/sim_lan95xx.hpp`) at the USB transfer interface,
  written from the datasheets, runs under the simulated host and the DWC2 register model.

## Consequences
- A 3B composition can drive the board's own Ethernet; the M1 compositions stay on
  CDC-ECM on QEMU (no LAN95xx model there), so selecting the LAN95xx in `rpi-3b` waits for
  a board (phase 15) or a QEMU device model.
- One transfer per frame costs throughput against MEF batching; a later option can add
  MEF with a copy, measured.
- The model and the driver are written from the same reading of the datasheet: the
  board is the independent check. Where that reading was unverified (the TX pad byte,
  the RX zero-length packet) the driver no longer depends on it.

## Evidence
`lan95xx_test` (bring-up, every start failure, the packet contract at full and high
speed, the RX and TX framing rules, link interrupts), `lan95xx_rx_fuzz`.
