# BCM2835 SDHOST, firmware, audio and clocks: adversarial review

Index: ids `BSF-`. Subject: `hal/bcm2835`: SDHOST, the mailbox and firmware calls, the framebuffer, PCM, PWM, clocks, watchdog, RNG, thermal sensor, timers, interrupts, mini UART.

Reviewed at 34c5ae53d by a session that wrote none of it. Nothing was fixed. The repros
are in `2026-12-23-bcm2835-sd-firmware-audio-clocks.patch` (test cases, and one switch for
the SDHOST model, `silent_without_card`). On `linux-gcc`, `linux-clang` and `linux-asan`
alike these new cases fail: 1 in `bcm2835_sdhost_test`, 1 in `bcm2835_pcm_test`, 2 in
`bcm2835_pwm_test`, 2 in `bcm2835_firmware_test`, 3 in `bcm2835_test`, 1 in
`bcm2835_soc_test`. Every older case passes. One more new case passes: a card write
canceled in every phase, which no case covered.

"The manual" is Broadcom's BCM2835 ARM Peripherals, 6 February 2012. "Linux" is v6.12.
Paths are under `hal/bcm2835/include/vtr/bcm2835/` unless they say otherwise.

"Confirmed" means that a repro shows the code doing it. Where the fault also depends on what
the silicon does, the finding says so.

## Findings, by what they do to a user

## BSF-01 — plausible: with the card taken out, SDHOST may read zeros and call it success

`detail/sdhost_impl.hpp` (`step_command()`), with `check_r1()` in
`libraries/storage/sd/include/vtr/sd/card.hpp:183`. High if the block behaves as the
Raspberry Pi kernel says; a board has to settle that.

The header (`sdhost.hpp:173`) says that a slot without a card answers no command
(`timed_out`), and the model always reports CMD_TIME_OUT. The Raspberry Pi kernel's driver
(`bcm2835-sdhost.c`, branch rpi-6.6.y, the end of its request path) says otherwise: "The
SDHOST block doesn't report any errors for a disconnected interface", and it turns a zero
answer to the three OP_COND commands into a timeout.

If that holds, a command to an empty slot ends with response 0 and no error. `check_r1(0)`
passes, because it looks only at the error bits; the card state in that response is `idle`,
which no card gives as its answer to a read. If the data lines read low as well, the block
sees a start bit, 512 bytes of 0 and a CRC16 of 0, which is the right CRC for them.

- **Shown** ("a card taken out whose block reports no error is no successful read"): with
  the model doing that, reads of 1 and of 4 blocks succeed with zeros. Writes fail, because
  the wait for the transfer state never sees `tran`.
- **Not shown:** that the silicon does it, and the level of the data lines. With pull-ups
  they read high, no start bit comes, and the read ends as `timed_out`. `pins.hpp`'s
  `route()` sets functions only, and `platforms/aarch64-kernel/demo/sd_demo.cpp` sets no
  pulls, so the lines are as the firmware left them.
- **A guard that needs no board:** require the state in the R1 of a data command to be
  `tran`.

## BSF-02 — confirmed: a PCM read ended by closing its port is counted in the next stream's format

`detail/pcm_impl.hpp:627` (`complete_rx()`), called from `finish_stopped()`. Medium: a panic,
or bytes that never arrived handed over as samples.

Destroying a port stops the stream; the next `poll()` completes its operations. `open()` may
run before that `poll()`, and it replaces `layout_` and `stream_`. `complete_rx()` then
works out `transferred` from the old read's words and the new stream's frame size. Writes
are safe: `stop_stream()` records theirs before anything changes.

Shown with an 8-bit mono stream followed by a 32-bit stereo one, which gives four times the
bytes: a read of 400 frames reports more than its 400 bytes, and a read of 2000 frames into
a 4096-byte buffer panics in `lease::commit()` (`n <= tailroom()`).

## BSF-03 — confirmed: the thermal sensor reads 5 °C low on every BCM2837

`thermal.hpp:37`. Medium: anything that acts on the temperature acts 5 °C late.

The default offset is 407000, and the header gives it as the trees' value "for the BCM2835
to BCM2837". Linux's `bcm2837.dtsi` has `coefficients = <(-538) 412000>`; 407000 is the
value for the BCM2835 and the BCM2836. The one caller in the tree, `soc_demo.cpp:187`, maps
`brcm,bcm2837-thermal` and takes the default without looking at the tree's coefficients.

QEMU shows it too: its sensor is a constant 25 °C, coded with an offset of 412. The boot
test `kernel_soc_raspi3b_qemu` expects `thermal: sensor 20.17[0-9] C` beside
`firmware 25.000 C`, so the wrong value is fixed in the test's pattern
(`platforms/aarch64-kernel/CMakeLists.txt:133`), and again in `tests/soc_test.cpp:232`.

## BSF-04 — confirmed: a canceled PWM apply that waits its turn completes only at the period's end

`detail/pwm_impl.hpp:89` (`next_due()`). Medium: the same kind of fault as BDG-03.

An apply made while an earlier one waits for its boundary has reached no register, so its
cancel has nothing to wait for. But `next_due()` gives the boundary for a waiting channel
and does not look at cancels, and the block has no interrupt. A loop that sleeps to
`next_due()` completes the cancel only then: up to a period late, and a period is up to 2^32
ticks (224 s at 19.2 MHz).

Shown with a period of 1 s: right after the cancel `next_due()` is still the boundary, most
of a second away. A `poll()` made at that moment does complete the apply, so a loop that
polls on every pass does not see the fault.

## BSF-05 — confirmed: a PWM apply canceled after its registers are written still takes effect

`detail/pwm_impl.hpp` (`wants()`, `poll()`). Medium-low.

`libraries/platform/pwm`'s header says that a cancel "restores the waveform in effect and
completes canceled, unless the boundary came first", and decision 0088 says the same. Here
nothing is written while a channel waits, so the restore is never made: with 990 ms of the
period left, the new waveform still goes into effect and the apply completes with it. The
caller does learn that, from the result.

- The shared contract suite has only a cancel before anything is written.
- `hal/rp1`'s PWM driver seems to do the same: its `step` does nothing in stage `load` but
  wait. That was read, not run.
- Either the drivers write the old values back, or the contract says that a written apply
  can no longer be canceled. Where RNG and DAT take effect at once (decision 0216 leaves
  that open), only the second is true.

## BSF-06 — plausible: the watchdog fires 4.6% early

`pm.hpp:29`. Low to medium: a keep-alive interval chosen close to the timeout resets the
board.

The header says a tick is 16 us. Linux's `bcm2835_wdt.c` counts 65536 ticks a second
(`SECS_TO_WDOG_TICKS(x) ((x) << 16)`), which is 15.26 us. By that, `watchdog_start(1000)`
fires after 954 ms, and the longest timeout is 16.0 s, not the header's 16.7 s. Neither
source is a datasheet, QEMU does not count, and `tests/bcm2835_test.cpp:487` repeats the
header's belief. The patch's case asserts Linux's number.

## BSF-07 — confirmed: the firmware's answer can be lost to a write beside its buffer

`firmware.hpp:91`. Low: the same kind of fault as BDG-02, but mostly detected.

The constructor asks for a buffer of 16 words, 16-byte aligned, and says nothing of cache
lines, which are 64 bytes on these cores. On a board `invalidate` cleans before it drops
(`DC CIVAC`). If something else in the buffer's first or last line is written between the
request and the answer, the line is dirty and its stale copy of the request goes over the
VideoCore's answer. On one core only an interrupt handler can do that.

- Shown with a memory policy that models lines: `board_revision()` fails.
- When the lost line holds the answer's header, the call fails with a property error. When
  it holds only a later part of a long message, request words could be read as answers; the
  callers' checks catch most of that.
- All five users have `alignas(16)`: `soc_demo.cpp:35`, `validate.cpp:158`,
  `usb_demo.cpp:380`, `runtime_bench.cpp:15` (all in `platforms/aarch64-kernel`) and
  `examples/web-app/rpi.cpp:162`. Each is a multiple of 64 bytes long, so aligning them to
  64 is enough.
- The case in the patch uses the alignment the header asks for. If the fix is a stricter
  contract, the case changes with it.

## BSF-08 — confirmed: a framebuffer is not given back when another tag went unanswered

`framebuffer.hpp:180` (`allocate_framebuffer()`). Low: VideoCore memory is lost until the
next allocation or reset.

The header says that a framebuffer the firmware allocated but that fails a check is released
before the error is returned. The code skips the release for every `fb_error::firmware`, and
that includes an answer in which the allocation succeeded and another tag, such as the
pitch, was not answered. Shown with the pitch tag unanswered.

## BSF-09 — confirmed: a stopped watchdog reports time left

`pm.hpp:52` (`watchdog_left_ms()`). Low. The comment promises 0 when stopped. The function
reads only the count, and `watchdog_stop()` writes only RSTC, so after a stop it answers what
was left. Shown on the model, which keeps the count as QEMU does; whether the silicon clears
it is not known. It has no caller outside the tests.

## BSF-10 — confirmed: a refused rate leaves a running mini UART running

`aux_uart.hpp:69` (`init()`). Low. The comment says that the UART "is left disabled". The
function returns before it writes anything, so one that the firmware or an earlier `init()`
enabled stays on at its old rate. The existing case starts from a disabled UART.

## BSF-11 — plausible: a second `firmware` object knows nothing of an unanswered call

`mailbox.hpp` (`reclaim()`), `firmware.hpp:91`. Low, and mostly a contract that is not
written down.

After `no_answer` the buffer stays the VideoCore's, and only the `mailbox` inside that
`firmware` object knows it. A new object on the same buffer clears it, sends, and takes the
late answer (the same word) for its own, perhaps before its request was processed. A buffer
whose storage ends with the object could be written by the VideoCore afterwards. No comment
says that one object must own the mailbox and that the buffer must outlive an unanswered
call; the README (`Ownership`) speaks only of the call's duration. The buffers in the tree
are all static. Reasoned from the code, not run.

## Suspicions, not proved

- **SDHOST, a loop that never sleeps:** SDHSTS bit 0 (DATA) may stand while the FIFO has room
  or data. If it can be set with no request running and does not clear, `poll()` counts a
  stray event and returns true each time.
- **SDHOST, R1b:** CMD7, and CMD12 after a read, wait for BUSY_IRPT. Neither reference shows
  that it comes when the card never goes busy. If it does not, each fails at `wait_limit`.
- **SD, the last block:** a CMD18 that ends at the card's last block may leave OUT_OF_RANGE in
  CMD12's answer, and `finish_transfer()` counts that as a failure. From memory the SD
  specification tells a host to ignore it there. Not checked, and outside this review's files.
- **The mailbox's bound:** it is about 100 ms by its comment, "more than the firmware takes for
  any property request". Linux waits 1 s. A slower allocation would end as `no_answer`, and
  its framebuffer would be lost.
- **A property answer left by a boot loader** makes the first call fail with `bad_answer`.
- **The framebuffer's address:** `parse_framebuffer()` accepts one inside the ARM's peripheral
  window (physical 0x3f000000 up; the test's good answer uses that address), and does not
  check that the alignment asked for was given.
- **The RNG's warm-up:** one read waits 100000 polls while the generator discards 0x40000
  samples. `hardware_source` tries 128 times, which probably covers it, spinning. A caller
  of `rng::read()` itself gets false.
- **The mini UART's receive overrun** (LSR bit 1, cleared by any read of LSR) is neither
  reported nor counted.

## Tests that prove nothing

Fifteen single mutants were run without the patch. These six survive the component's test
for that driver, and are in `2026-12-23-bcm2835-sd-firmware-audio-clocks-mutations.json`:
- `rng.hpp`: a warm-up count of 4. The case compares the register with the same constant.
- `framebuffer.hpp`: an alignment of 0 sent instead of the one asked for.
- `detail/pcm_impl.hpp`, `next_due()`: without the check for queued cancels, and without the
  check for a pending stop (two mutants).
- `detail/pwm_impl.hpp`: `first_` always 0, so channel 0 always goes first.
- `detail/sdhost_impl.hpp`: a failed request's block count not cleared. The next data command
  writes it again, so this may matter only to the silicon.

Two more, `firmware.hpp` without its `clean` or its `invalidate`, survive
`bcm2835_firmware_test` and are killed by `bcm2835_test`. The other seven were killed.

`tests/models.hpp`'s watchdog model counts "ticks" and gives them no duration, so no case
could have found BSF-06.

## Close-out questions

1. **Unwritten contracts:** whole cache lines for the property buffer (BSF-07); one
   `firmware` object for each mailbox, and a buffer that outlives an unanswered call
   (BSF-11); that the SDHOST pins need pull-ups (BSF-01).
2. **Contracts without cases:** `libraries/platform/pwm`'s cancel after the driver has
   written, and its cancel of an apply behind another; `next_due()` after a cancel or a stop
   (PCM, PWM). A canceled card write has a case in the patch. The shared suites were not gone
   through sentence by sentence.
3. **Callers repeating an old belief:** `soc_demo.cpp:187` and the pattern of
   `kernel_soc_raspi3b_qemu` (BSF-03); the five `alignas(16)` buffers (BSF-07);
   `tests/bcm2835_test.cpp:487` (BSF-06).
4. **Rows citing a dispatcher:** none: no compliance matrix cites `hal/bcm2835`.
5. **Comments found wrong:**

| path:line | says | code does |
|---|---|---|
| `thermal.hpp:9` | 407000 is the trees' offset for the BCM2835 to BCM2837 | the BCM2837's is 412000 (BSF-03) |
| `pm.hpp:28` | a tick is 16 us, 16.7 s at most | by Linux 15.26 us, 16.0 s (BSF-06) |
| `pm.hpp:52` | 0 when stopped | what was left (BSF-09) |
| `aux_uart.hpp:69` | the UART is left disabled | it is left as it was (BSF-10) |
| `framebuffer.hpp:12` | one that fails a check is released | not when a tag is unanswered (BSF-08) |
| `sdhost.hpp:173` | an empty slot is `timed_out` | true of the model; the Raspberry Pi kernel's driver says that the block reports no error (BSF-01) |

Checked and found correct: PCM's CS_A, MODE and channel fields, the PWM registers and
9.5's pin table, the GPCLK's MASH table, limits and stopping rule, the system timer, and the
mini UART's registers and baud formula, against the manual; CPRMAN's offsets, prescaler
bits, dividers and widths, the interrupt shortcuts, and SDHOST's divider and reset sequence,
against Linux. `property_buffer::find_in`'s bounds were traced; no fault found. Canceling an
SDHOST request leaves nothing that touches memory, as its header says.

## Rows and plan items to change

- Phase 13f, "BCM2837 on QEMU `raspi3b`": the ticked items for SDHOST, the firmware calls
  and framebuffer, PCM, PWM, the thermal sensor, the watchdog and the mini UART gain these
  findings as open sub-items. No item was ticked or changed here.
- The component README's "To verify on hardware": what SDHOST reports for an empty slot
  (BSF-01), and the watchdog's tick (BSF-06).
- Decision 0088 or `libraries/platform/pwm`: what a cancel after the write does (BSF-05).

## What was read

- **In full:** every header in scope and its `detail/` file; the SDHOST, firmware and clock
  models; `bcm2835_sdhost_test.cpp`; `libraries/storage/sd`'s `sd.hpp` and
  `detail/card_impl.hpp`; `libraries/platform/pwm`'s `pwm.hpp`; the op queue; the component's
  README.
- **In part:** the PCM and PWM models; the tests of PCM, PWM, GPCLK, the firmware, the clocks
  and the small drivers; `libraries/platform/i2s`; `hal/rp1`'s PWM driver;
  `platforms/aarch64-kernel`'s `board.cpp` and demos; decisions 0080, 0088, 0092 and 0216; the
  manual's chapters 2, 6.3, 8, 9 and 12.
- **Least covered:** `revision.hpp`'s tables, compared with nothing but memory. The raw OTP is
  not driven; the customer rows go through `firmware.hpp`, which was read.
- **Sources used:** Linux's drivers for each block, `bcm283x.dtsi` and `bcm2837.dtsi`; the
  Raspberry Pi kernel's `bcm2835-sdhost.c` and `bcm2708_fb.c`; QEMU 9.2's SDHOST, thermal and
  power-management models.
- **Could not be checked:** anything that needs silicon; SDHOST, the watchdog, the RNG and the
  thermal sensor against a datasheet, since none is public; the manual's errata page on
  elinux.org, which the first half found behind a bot check and this one did not try again.
- **Not run:** no QEMU boot. BSF-03's boot output is taken from the test's own pattern.
