# Changelog

## Unreleased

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
