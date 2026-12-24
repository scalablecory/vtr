# Changelog

## Unreleased

- Fixed: on the RP2040 and RP2350 `i2c_controller::start()` could only be `fault`, since
  their IC_COMP_PARAM_1 is not implemented and reads 0. `i2c_config::fifo_depth` gives the
  depth for such a block; one that tells its depths is believed. `i2c_model` has the case as
  an option (`tells_depth`), and `i2c_model::lines`, the two wires for a bus clear.
- `USAGE.md`, with `designware_freezer`, `designware_two_sensors`, `designware_flash` and a
  board file for an RP2350. They replace the one example there was.
- Breaking: every `start()` is `[[nodiscard]]`. The I²C and SPI controllers' is `in_use`,
  touching nothing, while a transfer is queued or running.
- Fixed: a second `start()` of the I²C or SPI controller disabled the block under a running
  transfer. After one that was refused, a transfer of a device bound before it timed out
  (I²C) or never completed (SPI); it is `fault` at once.
- Breaking: over a domain that is not coherent, `axi_dma_queue` refuses a destination that
  shares a cache line with bytes outside its lease (`unsupported`), and `ssi_axi_dma` leaves
  such a read to the FIFO. Both could lose received bytes behind a success. Known hazard:
  "A DMA destination needs whole cache lines".
- Fixed: `next_due()` of the DMA queue and of the SPI and I²C controllers is due at once
  after a cancel that `poll()` can act on, and a canceled wait for a chip select's idle time
  no longer delays another device.
- The SPI controller names CTRLR0's SSTE and writes it 0 (it was 0 before too), so a native
  select holds through a burst whatever the block resets it to. `ssi_model` has the bit as
  an option.

## 0.3.0

- DW_axi_dmac (`axi_dmac.hpp`): start with a bounded reset, channels claimed with their
  linked-list items, transfers memory to memory and to or from a peripheral paced by its
  handshake, chains split at `max_block_items`, completion by interrupt or poll, errors and
  a dropped link as `fault`, a bounded stop (disable, then abort) with a wedged channel kept
  out of use, generation-checked tickets, `dma_wmb` before the enable and `dma_rmb` after
  the end (decision 0095). The decoders `decode_intstatus` and `chain_progress`.
- `axi_dma_queue.hpp`: a lease queue on one channel (copy, to and from a peripheral) with a
  bound, cancel, and a wedged channel's leases kept in their slot.
- The SPI controller's DMA path (`ssi_dma` concept, `no_ssi_dma` by default; `ssi_dma.hpp`'s
  `ssi_axi_dma`): DMACR, DMATDLR and DMARDLR, the FIFO filled before SER, and a native select
  carrying any length.
- Register models: `axi_dmac_model` (with its port and fault switches), DMACR, DMATDLR,
  DMARDLR and the handshakes in `ssi_model`, `lockstep` for two models in one time.
- `designware_dma_test`, `designware_ssi_dma_test`, and DMA inputs in `designware_fuzz`.
  Every DW_axi_dmac register is unverified (Linux's dw-axi-dmac driver).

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
`designware_bench` and an example.
