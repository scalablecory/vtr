# 0278: Sound that a late program cannot spoil

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
- Date: 2026-12-28
- Phase: 12m
- Governs: `hal/rp2350/`, `hal/pico2/`, `libraries/platform/i2s/` (sound out of an RP2350)

## Context

Decision 0274 made sound a function of frames, and 0276 a Pico 2 one object with a list.
The RP2350 has no I2S block: its PIO makes the wires' signals, and its DMA feeds the PIO.
A DMA channel does not wind its read address back, so the usual pair of channels that
start each other plays the last half for ever, or what lies behind the buffer, when the
program does not come in time. Both are loud, and a panic would leave them running.

What an amplifier does is the data sheet's of the MAX98357A (Maxim 19-6779): without BCLK
it goes to standby with its outputs at high impedance; LRC must not stop while BCLK runs,
which can put a large DC voltage on the speaker; it does not fade by itself when it is
shut down, and asks the program to do so. It says nothing of how long BCLK has to stand
still.

## Alternatives

- **Two channels that start each other**, stopped by an interrupt: silence then depends on
  the program being in time, which is the case it is for.
- **A ring of memory that the DMA goes round**: the same, and the last sound again for
  ever.
- **The processor feeds the PIO**: the eight samples of the FIFO last 83 microseconds at
  48 kHz, and a line of text holds the core for 4 ms.
- **Another system clock, so that 44.1 kHz is exact too**: see item 3.

## Decision

1. **Silence is what the hardware does without the program.** The PIO program looks once a
   frame whether a whole frame waits. If not, it sends a frame of zeros and raises a flag,
   which is the news that the last write was heard, or that there was a gap. The clocks go
   on. So the two sides cannot be swapped, and nothing is heard twice.
2. **One channel feeds the PIO, and a second gives it the next write.** When the player is
   through it starts the loader, which copies the count and the address of the next lease
   into the player's registers: two words, some ten cycles. Behind them lie two zeros, and
   an address of 0 starts nothing (12.6.3.1). So no channel reads past a lease. The data
   sheet forbids two channels on one request (12.6.4.2), so the halves have no channel
   each.
3. **The processor's clock stays at 150 MHz.** The fractional divider gives 48 kHz exactly
   and 44.1 kHz 41 millionths too slow, and no edge is more than one cycle, 6.7 ns, from
   its place (computed, and seen on the model). That is above the 0.5 ns of jitter that
   the amplifier's data sheet names for noise below 40 kHz, and below the 12 ns that it
   names above it. A clean integer divider would need 153.6 MHz for the one and 141.1 MHz
   for the other, and a USB or a serial port that lives with either. A rate that is more
   than 500 millionths off is refused, in the list when it is compiled.
4. **A part of the list is the port itself**: `pico2::i2s_out<20, 18>` gives an
   `i2s::output`, so `play` takes it. `i2s` therefore has `output` and `input` beside
   `port`, and a `record` on an amplifier does not compile.
5. **A list has one.** It takes PIO0 whole, and DMA channels 0 and 1. A second is refused
   by name when it is compiled. PIO1 could serve one; nobody asked for two amplifiers.
6. **Each end of a program is silent**, by the table below. A panic does not stop the DMA:
   it puts the pins at rest first, as for every part, and the channels end by themselves
   with what was queued, at most the memory given to `play`. They only read. A hook in the
   panic for each part would cost every program, also those without sound, a call and a
   pointer.
7. **A sound that is cut off clicks**, and no driver can mend that: a stop is at once. The
   guide's bell shows the fade, begins 42 dB below full scale and stays 18 dB below it.

| What happens | What is heard | What the chip does with memory | Test |
| --- | --- | --- | --- |
| nothing is played yet | nothing: the wires are low, no clock | nothing | `pico2_sound_test` "the wires are low" |
| the program is late | silence from the next frame on; `gaps()`, `after_gap()` | the player has stopped at the lease's end | "a program that is late", `rp2350_i2s_test` "random lateness" |
| the sound ends | zeros, until `stop()` | nothing | `rp2350_i2s_test` "after a late write's place" |
| `stop()` in the middle | silence at once, a click | aborted before it returns | "stop() in the middle" in both |
| the task is gone, the computer goes on | the write to its frame's end | the lease stays until then | `rp2350_i2s_test` "a task that is gone" |
| the program ends | silence at once | aborted before the computer is gone | "when the computer ends" |
| an exception leaves a task, a panic, a fault | silence at once | read on for what was queued, then nothing | "a panic in the middle"; `pico2_start_fault_qemu` for the way there |
| the watchdog's reset | the clock stops, each wire stays at its level | every block is in its reset | "after a watchdog's or a debugger's restart" |
| a debugger's restart | the old sound until the start-up, some microseconds | reset before the variables get their values | the same |
| a later part does not start | nothing | nothing | "a later part that does not start" |
| a write is cancelled | to a frame's end, a click; the next follows | aborted before its lease goes back | `rp2350_i2s_test` "a cancel ends the playing write" |
| a sound at once after `stop()` | each of its frames whole: the clocks rest 16 bit clocks first | reads the new write | "begins at once after a stop" |
| a bus error | silence; the write that it hit says `fault`, the next goes on | the channel has stopped | `rp2350_i2s_test` "a bus error", "at the first sample" |
| memory that answers late | silence for whole frames, and told | reads on | `rp2350_i2s_test` "memory that does not answer" |
| memory that does not answer for 100 frames, 2 ms | silence; the write says `fault` | aborted | `rp2350_i2s_test` "samples that never come" |
| samples lost or left over after an abort (see Consequences) | at most the rest of a write wrong; the FIFO is cleared, and it is told | aborted | `rp2350_i2s_test` "requests that a cancel left", "a wrong place", "half a frame" |
| a DMA channel that does not stop | a panic, which puts the pins at rest | may read on, so no lease goes back | `rp2350_i2s_test` "cannot be stopped" |

The last is a panic because the other two answers are worse. Memory that goes back while
the chip reads it is a use after free. A lease that is kept for good would leave its task
waiting without a word.

The rest before the clocks is three instructions of the PIO program, no time of the
processor, and 10 microseconds at 48 kHz. So it is in the driver, and no sentence asks the
program to wait.

## Consequences

- The FIFO holds four frames, so a write is told as done up to four frames, 83
  microseconds, before its end is heard.
- What a cancel leaves unplayed in `play`'s memory is not faded.
- After an abort the driver assumes that the next start counts the FIFO's requests anew,
  and that READ_ADDR counts the samples that have arrived. The data sheet has no word on
  either. [A measurement](https://www.linusakesson.net/programming/rp2350/dreq.php) on an
  RP2350 A2 (2026-12-07) found that starting a channel clears the count; it does not speak
  of aborts. A write to CTDREQ, which the data sheet offers for it
  (12.6.10), did there not do what the data sheet says, so the driver has none. It checks
  what came instead.
- What stays unknown until a board plays: those two, what the amplifier does in the first
  milliseconds of a clock, and how the steps of 6.7 ns sound.

## Evidence

- `rp2350_i2s_test`: items 1, 2 and 3 on models of the PIO and the DMA, with an ear on the
  wires that takes them bit by bit; `i2s`'s contract suite over the driver.
- `pico2_sound_test`: items 5 and 6 on the simulated Pico 2, 30 instants of an end and 24
  of a restart. `i2s_pico2_test`: items 4 and 7, the guide's two programs.
- RP2350 datasheet: 11 (PIO), 12.6 (DMA), its errata E5 and E8; MAX98357A data sheet.
