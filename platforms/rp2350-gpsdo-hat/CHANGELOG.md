# Changelog: rp2350-gpsdo-hat

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- "PPS was at your clock X": `$PVTRX` each second, from the edges of the Pi's clock around
  the instant at which the second began (`pi_clock.hpp`). `pi_clock_hz = 0` in the
  configuration is a board without that clock.
- The Pi's commands (`commands.hpp`): `OUTPUT` for the three sentences, `DELAY` and `BAUD`,
  each answered with `OK` or with `ERR` and a reason. What the firmware cannot do yet it
  refuses.
- Fixed: the outputs' controller was called without the read-backs of its second. No
  controller is in the image yet.
- Fixed: after a converter had been started again, the firmware refused every PPS, for good:
  the new index 0 was taken for the first one. Reference time now goes on through it.
- Fixed: the offset of the OCXO PPS, in `epoch` and in `$PVTRT`, was up to half a second
  wrong, by where in a second the board had started. Before the first PPS there is none.
- The twin counts how often the truth lies within the figure that the board tells its host
  (`hatproto::epoch::good_to()`, decision 0249). A pulse whose phase is no number counts as
  no pulse (`gpsdo`'s fix), for 84 bytes of code.
- A converter that gave no result for a second is asked with `check()`: one that lost its
  settings is started again at that second's end, where it stayed silent until the image
  started again. New counters: `converter_restarts`, `converter_absent`.
- Fixed: a result that the converters' FIFOs held from before the common index 0 was taken
  for one after it.
- Fixed: with the SPI's transmit FIFO full, one byte of a frame for the Pi went out after
  newer ones, or was lost. The queue and its pump are in `byte_ring.hpp`.
- The twin uses `ti`'s renamed register models (`dac8830_model.hpp`, `tmp117_model.hpp`).
- First version (plan/adhoc/gpsdo-hat.md items F3 and F4): the GPSDO HAT's firmware as a
  vtr image for the RP2350. The composition (the measurement core, the drivers, the
  receiver's and the host's protocols, the outputs' seam) over a board; the RP2350 board
  and the Cortex-M33 image with its IMAGE_DEF; the simulated twin, the same composition
  on the drivers' register models behind the L8 clock model, closed loop with faults.
