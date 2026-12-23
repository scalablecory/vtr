# Changelog: rp2350-gpsdo-hat

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Fixed: with the SPI's transmit FIFO full, one byte of a frame for the Pi went out after
  newer ones, or was lost. The queue and its pump are in `byte_ring.hpp`.
- The twin uses `ti`'s renamed register models (`dac8830_model.hpp`, `tmp117_model.hpp`).
- First version (plan/adhoc/gpsdo-hat.md items F3 and F4): the GPSDO HAT's firmware as a
  vtr image for the RP2350. The composition (the measurement core, the drivers, the
  receiver's and the host's protocols, the outputs' seam) over a board; the RP2350 board
  and the Cortex-M33 image with its IMAGE_DEF; the simulated twin, the same composition
  on the drivers' register models behind the L8 clock model, closed loop with faults.
