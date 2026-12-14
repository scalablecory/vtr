# Changelog

## 0.2.0

- DW_apb_i2s as decision 0088's I²S controller (`i2s.hpp`): one stereo port on channel 0,
  the I²S format, 16-, 24- and 32-bit samples in 16-, 24- or 32-bit slots, the controller
  role on a master build (the frame rate from the fixed bit clock, within
  `rate_tolerance_ppm`) and the target role on a slave build; the FIFOs serviced by TXFE and
  RXDA, by interrupt or by poll; underruns and overruns reported as `discontinuity` and
  counted; cancel at a frame; stop; timeout when no clock comes; TXFO and a dropped link as
  fault. Its register model (`testing/i2s_model.hpp`), `designware_i2s_test`, and I²S inputs
  in `designware_fuzz`. The registers are unverified (Linux's sound/soc/dwc and RP1
  Peripherals 3.7).
- The controllers' submission queue is `vtr::io::op_queue` (async-io's `op_queue.hpp`);
  `detail/op_queue.hpp` is gone.

## 0.1.0

First release, experimental (decisions 0088 and 0098): the DW_apb_i2c controller (7-bit
master, standard, fast and fast-plus rates, NAK, arbitration, stretch and stall bounds, the
bus clear through recovery lines) and the DW_apb_ssi controller (modes 0 to 3, 4 to 32-bit
words, native and GPIO chip selects), polled or by interrupt; the DW_apb_i2c register map
and SCL counts shared with `rp2350`; the register models, virtual clock and drive loop in
`testing/`; `designware_i2c_test`, `designware_ssi_test`, `designware_fuzz`,
`designware_bench` and `designware_example`.
