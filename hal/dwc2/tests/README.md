# dwc2 tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/dwc2/tests/mutations.json`).

## dwc2_test

`tests/dwc2_test.cpp` (linux-gcc, linux-clang, linux-asan). Every case runs over the
register model (`tests/sim_dwc2.hpp`) and fails on any register access the core would
refuse, any device rule broken (a channel re-enabled while running, a misaligned HCDMA, a
status stage the wrong way, an access outside the stage's mapping), any data toggle out
of step, and any mapping left behind. The model also checks HCCHAR.LSPDDEV against the
device's speed and restarts an endpoint's toggle at CLEAR_FEATURE(ENDPOINT_HALT), as a
device does.

- The shared packet contract runs for CDC-ECM over the driver.
- The ECM transmit deadline: a function that NAKs its OUT data for good, the running
  send's channel halted at the deadline, and with CHDIS ignored the slot and the mapping
  kept until the channel completes.
- Recovery after a loss: the device detached mid-transfer and the supervisor
  re-enumerating it; a teardown that waits for a channel that does not halt, and a
  restart refused meanwhile.

## dwc2_channel_fuzz

`fuzz/channel_fuzz.cpp` feeds hostile halt status (HCINT, HCTSIZ) to running channels and
checks that no transfer reports more than it asked for (a control read: wLength).

## QEMU

On QEMU raspi3b: `kernel_usb_raspi3b_qemu` and the Pi compositions (`platforms/rpi-3b`,
`platforms/rpi-zero-2w`).
