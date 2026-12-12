# 0081: The LAN95xx USB Ethernet driver: a vendor-protocol packet device in `hal/`, one frame per transfer

- Status: proposed
- Date: 2026-12-12
- Phase: 13b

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

## Decision
- `hal/lan95xx` (`vtr::lan95xx`, driver, header-only): `lan95xx::device<H, T, Slots>`,
  an `io::packet_device`; `is_lan95xx` and `find_function` to recognise the function;
  `start()` resets the chip and PHY (bounded polls), sets the address (given, as the Pi
  firmware's device tree gives it, else the EEPROM's), one frame per transfer, MAC and
  PHY on; `run()` reads the interrupt endpoint and follows the PHY's link interrupts.
- One frame per bulk IN transfer; a pad byte instead of a zero-length packet.
- No checksum offload, no VLAN filtering, no multicast hash (all multicast is passed),
  no Wake-on-LAN or suspend.
- A function model (`tests/sim_lan95xx.hpp`) at the USB transfer interface, written from
  the datasheets, runs under the simulated host and the DWC2 register model.

## Consequences
- A 3B composition can drive the board's own Ethernet; the M1 compositions stay on
  CDC-ECM on QEMU (no LAN95xx model there), so selecting the LAN95xx in `rpi-3b` waits for
  a board (phase 15) or a QEMU device model.
- One transfer per frame costs throughput against MEF batching; a later option can add
  MEF with a copy, measured.
- The model and the driver are written from the same reading of the datasheet: the
  board is the independent check.

## Evidence
`lan95xx_test` (bring-up, every start failure, the packet contract at full and high
speed, the RX and TX framing rules, link interrupts), `lan95xx_rx_fuzz`.
