# 0216: The BCM2835's clock outputs, PWM and PCM

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13f
- Governs: `hal/bcm2835/`

## Context
Phase 13f asks for the last three of the BCM2837's blocks: the general-purpose clocks on
pins (GPCLK), PWM and PCM (I²S), the latter two as decision 0088's `pwm::controller` and
`i2s::controller`. QEMU 11 has none of them (PCM reads 0, PWM is not there; of GPCLK it
has the registers and no output), so each has a register model written from the BCM2835
ARM Peripherals manual. The manual is silent at the points that matter most: when a new
PWM range or duty takes effect, what a stopped channel puts out, and how deep the PCM FIFO
is.

The three share the clock manager: PWM and PCM run from a generator of their own, which
the firmware or another driver may already have running.

## Alternatives
- **Take a running generator over.** The Pi's firmware plays analogue audio through PWM
  and its clock, and a Pi 3B's device tree gives GP2 to the Bluetooth chip's UART.
  Rejected: a constructor (or `start()`) refuses a generator that runs.
- **PWM: complete an apply when it is written.** Its caller would be told of a waveform
  that is not out yet. Rejected.
- **PCM by interrupt.** INTEN_A and the thresholds may not be changed while the block
  runs, and the transmit interrupt is a level that stays while a queue's last words drain.
  Rejected; the way past `poll()`'s deadline is DMA.
- **PCM: hide a gap by going on.** The two channels can change places after one (8.5).
  Rejected.

## Decision
- **1. A generator has one owner.** `clock_output`, `pwm_block` and `pcm_controller`
  refuse one that already runs, and give theirs back stopped. A stop that does not
  complete within its bound is reported, and leaves nothing driven that the driver can
  prevent.
- **2. A clock pin carries only a running clock.** `clock_output` gives the pin its
  function after BUSY, and makes it an input before a stop. The manual's limits (125 MHz;
  25 MHz with MASH, on the highest of its frequencies) are refused before a register is
  written.
- **3. PWM is right under either reading.** An apply completes by time: when its waveform
  must be in effect if the block waits for the period's end, which is also after it if the
  block does not. A channel disabled with inverted polarity is not stopped but runs at a
  duty of 0. Writes are spaced for the synchroniser; one that BERR reports is made again a
  bounded number of times, then the apply is `fault` and the earlier waveform is written
  back.
- **4. PCM reports every gap and keeps the channels in place.** The FIFOs are served by
  `poll()`. `service_slack()` is how late it may be: 979, 489 and 244 us for 16-bit stereo
  at 48, 96 and 192 kHz; 479, 239 and 119 us for wider stereo. After a gap TXSYNC or
  RXSYNC is looked at before the next word, and one word is padded or skipped. The gap is
  in the completion of the operation it fell in.
- **5. The concepts' operations stay values.** `attach`, `quantize`, `apply`, `open`,
  `read` and `write` return `pwm::error` and `i2s::error`, because decision 0088's
  concepts require them `noexcept`. Everything else throws (decision 0096): the
  constructors, `clock_output`'s `start()` and `stop()`, with the codes of
  `vtr/bcm2835/error.hpp`.

## What each promise is, what ends it, and its test
The tests are `bcm2835_gpclk_test` (G), `bcm2835_pwm_test` (W) and `bcm2835_pcm_test` (P).

| Promise | Ended by | Test |
|---|---|---|
| The pin is a clock output | `stop()`, destruction | G "the pin carries the clock only while the generator runs" |
| GPCLK's generator is the output's | `stop()`, destruction; a stop past its bound leaves it running and the pin an input | G "a generator that does not stop leaves the pin an input" |
| The clock's rate is what was asked | the next `start()` or `stop()` | G "the peak rate is Table 6-33's" |
| PWM's generator is the block's | destruction | W "the clock is the block's from construction to destruction" |
| A waveform is in effect | the next apply | W "no apply completes before its waveform is in effect" |
| A given-up write's damage | the earlier waveform holding, retried by `poll()` | W "after a CTL write given up", "a block that takes no write is tried at intervals" |
| PCM's generator runs | `stop()`, a failure, the port's end | P "the generator is taken stopped and given back stopped" |
| A PCM buffer is the driver's | its completion; the hardware never has its address | P "stop ends both streams at once", the contract's cases |
| The channels keep their places | nothing: checked at each word after a gap | P "after a gap at any phase of a frame" |
| PCM fails in a bounded time | the bit clock missing for a FIFO's time and `slack` | P "with no bit clock both directions time out", "a generator that does not stop" |

## Consequences
- **For phase 13j's E9:** item 5's operations are the ones to convert, with decision
  0088's concepts and their other implementations (`hal/rp1`, `hal/designware`).
- An apply of a PWM waveform may complete up to a period after it took effect.
- A composition that cannot promise `service_slack()` needs PCM's DMA, which is not there
  yet: `dma_channel` has the DREQ pacing, but the i2s port would need a cyclic chain and
  its own accounting of gaps.
- An error of the synchroniser, or a clock that stops under PWM, is not seen: nothing in
  the block shows it.

## To verify on hardware
- PWM: when RNG and DAT take effect; the level of a stopped channel with POLA set; whether
  the spacing of writes keeps BERR clear.
- PCM: the FIFO's depth (64 words is inferred from the 7-bit request levels; a preload
  that fills it measures it); clearing TXERR and RXERR while the block runs; the reading
  of TXSYNC and RXSYNC (a clear flag: the next word is the second channel's). The errata
  page on elinux.org notes that the manual contradicts itself on which bits of CS_A may be
  written then.
- GPCLK: the limit at the pin under load.

## Evidence
- Register models in virtual time: `vtr/bcm2835/testing/pwm_model.hpp` (both readings of
  item 3), `pcm_model.hpp` (a bit clock at a time), `clock_models.hpp`.
- Decision 0088's contract suites pass on the PWM and PCM drivers over them.
- The Pi 3B's use of GP2: `bcm2837-rpi-3-b.dts` in the Linux tree, the `uart0` node's
  pins.
- The stage structure of the PWM driver follows `hal/rp1`'s, and the PCM port's stream
  structure follows `hal/designware`'s.
