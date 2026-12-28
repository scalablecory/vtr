# Changelog: bcm2835

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Breaking: `pm::watchdog_start` takes a `time::duration`, and refuses none and less than
  none. `watchdog_max` and `watchdog_left()` are durations, in the places of
  `watchdog_max_ms` and `watchdog_left_ms()`. It never fires before its time.
- `mini_uart_receiver` (`vtr/bcm2835/aux_uart_receiver.hpp`): the mini UART for
  `serial::port`, which gives a program whole lines and sends its texts (decision 0273).
  `aux_uart::drained()`: whether the last character has left the pin. `pin_groups::uart0`:
  the PL011 at a Pi's header.
  Usage guide unchanged: `serial-port`'s guide shows how to send.
- `question` (`vtr/bcm2835/question.hpp`): a question to the firmware that is asked again
  and again and does not hold the core. It ends within a second, any code but 0 in the
  buffer is an answer, and it works again after a silence.
- `testing::mailbox_model` holds eight messages, and can stop, refuse and lose a message.
- `bsc` takes the bus's two wires as an optional last argument (`bus_lines`, in
  `bsc_lines.hpp`): it looks at them before each START and after each STOP, and one that
  stays low is `bus_stuck` (decision 0243). A program that gives none is unchanged. Known
  hazard: a BSC without its lines reads zeros from a short.
- `testing::firmware_model` answers the question for the network address
  (`network_address`).
  Usage guide unchanged: no example of it asks for the address.
- The BSC's registers are in `bsc_regs.hpp`, which `bsc.hpp` includes.
- `describe` for `mailbox_error`, `property_error`, `firmware_refusal`, `firmware_error`,
  `fb_error`, `fb_failure`, `clock_error`, `thermal_error` and `dma_error`: each error in
  words, for the person who runs the program.
- Fixed: a request submitted from the completion of one that `sdhost::shutdown()` ended was
  ended by the same shutdown, also when the program had started the host again. The
  shutdown ends what was submitted before it.
  Usage guide unchanged: it names the SD host's header, and starts no card.
- The register models are public, for a program's own tests: the headers of
  `vtr/bcm2835/testing/`, in namespace `vtr::bcm2835::testing`.
- Fixed: a second `dma_channel::init` reset the channel under a running transfer, and
  mapped the control blocks again without ending the first mapping. It is `in_use` during a
  transfer, and maps them once. Control blocks the engine cannot reach no longer stay
  mapped. Breaking: `init` is `[[nodiscard]]`.
  Usage guide unchanged: it names the DMA header, and starts no channel.
- [USAGE.md](USAGE.md), a guide, with the examples `bcm2835_mast` and `bcm2835_mast_pi` in
  place of `firmware_example`.
- Breaking: `pm::watchdog_start` returns whether it started the watchdog. A time above
  `watchdog_max_ms` (15,999) is refused and changes nothing; it was shortened to 16 s
  without a word.
- Fixed: after an answer that never came, each later firmware call waited a second before
  it gave `abandoned`. Now the first of them waits, and the others are refused at once
  until the late answer is there.
- Breaking: a BSC transaction whose repeated START came too late, and went out as STOP and
  START, is `i2c::error::late`; it was a success, and could hand over another register's
  bytes. `bsc_config::restart_may_become_stop_start` keeps the old way for devices that
  accept it, and QEMU's BSC needs it. Known hazard, new: "A late `poll()` ends a
  write-then-read as `late`".
- Breaking: `allocate_framebuffer` and `parse_framebuffer` take an `fb_window`, the end of the
  ARM's memory and the first peripheral register, where they took the first alone, and
  refuse a framebuffer that reaches the registers (`fb_error::overlaps_registers`).
- Breaking: a mailbox message that names another buffer no longer ends a call
  (`mailbox_error::bad_answer` is gone): it is dropped and counted, and so is what an
  earlier stage left there before the call. A boot loader's leftover answer made the first
  call fail.
- A firmware request waits at most 1 s in all (`mailbox_wait`), where a late answer, a full
  mailbox and the request's own answer could each take that long. `mailbox` and `firmware`
  take the clock that measures it as their last template and constructor argument; without
  one they count looks at the status register (`poll_clock`), as before. `mailbox_max_polls`
  is gone.
- `aux_uart::overruns()` counts receive overruns.
- `sdhost` no longer waits for the end of busy after CMD7 and after a read's CMD12, as Linux
  does not: on a block that reports none, each would have failed at `wait_limit`.
- Fixed: a PWM apply canceled after its registers were written completed with its waveform,
  and then the old one came back; one canceled between two register writes completed
  `canceled` with one of them in effect. From the first write an apply now completes with
  its waveform, which stays.
- Breaking: `dma_channel` refuses a destination that shares a cache line with bytes outside
  its lease when the domain is not coherent (`unsupported`, both leases back); it took it,
  and could lose received bytes behind a success. Known hazard: "A DMA destination needs
  whole cache lines".
- Fixed: a DMA chain is done only once CS shows no write outstanding: the manual lets
  ACTIVE clear before the last write has landed. Errors that an earlier owner left in DEBUG
  are cleared by `init()`.
- Fixed: `next_due()` of `dma_channel`, `bsc`, `spi0` and `aux_spi` is due at once after a
  cancel that `poll()` can act on. A program that slept until `next_due()` let a canceled
  DMA transfer run to its bound. A canceled wait for one chip select's idle time no longer
  delays another device.
- Fixed: a GPIO detector that firmware left on for a pin nobody armed held the interrupt
  line for good; `poll()` turns it off when it fires, and `arm` turns all of a pin's
  detectors off before it turns its own on. A pin given back during a level wait can be
  waited for by its next owner before the next `poll()`.
- Breaking: `firmware` refuses a buffer that is not whole cache lines when its memory is not
  coherent (`misaligned`, nothing sent); a write beside it could undo the VideoCore's answer.
- Breaking: `thermal` takes its SoC's coefficients, `thermal_bcm2835` (the BCM2836's too) or
  `thermal_bcm2837`; its default read 5 °C low on a BCM2837.
- Fixed: the watchdog counts 65536 ticks a second (`watchdog_ticks_per_s`, was
  `watchdog_tick_us` of 16), so it no longer fires 4.6% early; its longest timeout is
  16.0 s. `watchdog_left_ms()` is 0 when it is stopped. Known hazard: "The watchdog's tick
  is Linux's".
- Fixed: `allocate_framebuffer` gives back a framebuffer whose message has another tag
  unanswered, and refuses one that is not aligned as asked. A refused rate turns the mini
  UART off, also when an earlier stage had it on.
- Fixed: the PWM's `next_due()` is due at once for a canceled or superseded apply that
  waits behind another. A PCM read ended by closing its port is counted in its own
  stream's format, not in the next one's.
- Fixed: SDHOST's data flag, which is a state and no event, no longer keeps an idle host's
  `poll()` returning true.
- The mailbox is waited for up to 1 s, as Linux does, not 100 ms.
- Known hazards, new: "An empty SD slot may answer" and "A canceled PWM apply can still take
  effect".
- `bsc` takes rates down to core clock / 65534 (`bsc_max_cdiv`, was 32768); `aux_spi` takes a
  chip-select set-up of up to a whole clock.
- Known hazard, new: "A target that stretches the clock can corrupt a BSC transfer".
- `gpio_bank` takes `bool Levels` as its last template argument, off by default: its pins
  are then `gpio::level_input` (`wait_level`), by GPHEN and GPLEN. A pin armed for edges
  refuses a level wait, and the reverse (`unsupported`): GPEDS has one bit for both.
- Fixed: on a pin armed for both kinds, an edge between the write that clears GPEDS and
  the read of GPLEV was reported by that poll and again by the next. GPLEV is now read
  before and after the write, and GPEDS once more when it changed: one more read a poll
  that finds such a pin's edge, none otherwise. Known hazard: "An edge while a pin is being
  armed for both kinds."
- `sdhost.hpp`: the SDHOST controller as an `sd::host_controller` (decision 0080), by
  programmed I/O, with its register model; `pin_groups::card_sdhost` and `card_sdhci` for
  the card's pins. Known hazards: "SDHOST's clock follows the core clock" and "SDHOST is
  known from two programs only".
- `aux_uart` has `room` and `send`, for a writer with a wait of its own.
- Interrupts (decision 0215): `bsc`, `spi0`, `aux_spi` and `dma_channel` take `bool
  Interrupts` as their last template argument, off by default; the bounds stay.
- A stopped DMA channel whose writes have not landed keeps its transfer's leases
  (`wedged()`) until they have, where it gave them back (breaking for a caller that counts
  on every buffer: such a transfer completes as `fault` with none). Destroyed then, the
  driver leaks them.
- `pl011_dma.hpp`: the PL011's bytes through two DMA channels, a device for
  `arm::pl011::port`.
- Decision 0216: `gpclk.hpp` (`clock_output`, a generator and its pin), `pwm.hpp`
  (`pwm_block`, two channels in mark and space mode) and `pcm.hpp` (`pcm_controller`, one
  polled I²S port in all five formats), with register models; the PWM and I²S contract
  suites pass. `error.hpp`: the library's codes and error domain.

- The bus drivers' submission queue is `vtr::io::op_queue` (`vtr/io/op_queue.hpp`,
  async-io); `vtr/bcm2835/op_queue.hpp` is gone (breaking for a file that included it).

## 0.1.0

- Phase 13f (decision 0094, proposed): the buses as no-OS implementations of decision
  0088's concepts, polled with a bound per transaction: `bsc<B, Clock>` (I²C; the
  repeated START queued while the controller is on the segment before, missed ones
  counted), `spi0<B, Clock>` and `aux_spi<Aux, B, Clock>` (SPI); `pins.hpp`, the bus
  blocks' pin groups and `route`; `dma_channel<B, Domain, Clock>`, a legacy DMA channel
  (copies and DREQ-paced peripheral transfers, chained control blocks, through a DMA
  domain). Register models for each (`bsc_model.hpp`, `spi0_model.hpp`,
  `aux_spi_model.hpp`, `dma_model.hpp` with a cache model of a non-coherent SoC); the
  contract suites pass on them; BSC1 and DMA booted on QEMU raspi3b
  (`kernel_bus_raspi3b_qemu`).
- Phase 13f (decision 0092, proposed): the GPIO bank as the no-OS implementation of the
  portable GPIO concepts (static and run-time pins, pin mux, the pull, edge interrupts)
  and the pad groups; CPRMAN's rates and the ARM's generators; the thermal sensor; the
  board revision code and the composition check; the framebuffer through the property
  channel; the firmware's serial, model, OTP rows, clocks, power domains, temperature
  limit and throttling state, with `firmware_refusal`. Firmware, GPIO and clock models;
  `bcm2835_firmware_fuzz`; `bcm2835_gpio_asm_check`; booted on QEMU raspi3b
  (`kernel_soc_raspi3b_qemu`, a screendump checked).
- 13b review fixes: `next_pending` decodes the shortcut interrupts (P13B-8); the system
  timer's `arm` reports a compare the counter already passed (`compare::passed`,
  P13B-10); a mailbox call that timed out leaves its buffer to the VideoCore until its
  late answer is taken (`reclaim`, `mailbox_error::abandoned`, P13B-9).
- First version (phase 13b): the BCM2835 interrupt controller and the BCM2836 per-core
  controller, the system timer and its clock, the mini UART, the VideoCore mailbox and
  property channel with the firmware calls, the RNG as a `random::hardware_source`, and
  the PM block's watchdog, reset and power-off. Register-model tests; booted on QEMU
  raspi3b by `platforms/aarch64-kernel`.
