# Scratch: sound as a part of a Raspberry Pi Pico 2

Removed before the report. The brief is in `build/brief.md`.

## Design

- `rp2350::i2s_transmitter` (hal/rp2350), an `i2s::controller` that only plays: a PIO
  program, one DMA channel for the samples and one that loads it with the next write.
  `pico2::i2s_out<20, 18>` (hal/pico2) is the same with the pins and the form in the list,
  and is itself what `i2s::play` takes.
- `i2s::output` and `i2s::input` as concepts: `play` wants the first, `record` the second,
  `port` is both. So a `record` on `i2s_out` does not compile.
- The PIO program looks once a frame whether a whole frame waits in its FIFO. If not, it
  sends a frame of zeros and raises a flag. So a late program is silent by hardware, the
  sides cannot be swapped, and the flag is both "the last write was heard" and "a gap".
- One data channel holds the DREQ (12.6.4.2 forbids two on one). The next write is a block
  of two words that a second channel copies into the first one's registers when it is done.
- An abort leaves TRANS_COUNT at zero, so what was moved is read from READ_ADDR.

## Order

1. `regs`: `sim_space::add` panics when full. 2. `clocks::buses` from the chip.
3. Models: DMA (narrow writes, alias 3, INTE0), PIO (faster). 4. The driver, the contract.
5. The part, the simulated amplifier, ways to leave. 6. The tea timer, its image, guides.
7. A reader. 8. Mutants, documents, gate.
