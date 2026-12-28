# 0273: A Raspberry Pi program in a screenful

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
- Date: 2026-12-27
- Phase: 12m (batches 14 and 15)
- Governs: `hal/raspberry-pi/`, `hal/bcm2835/`, `hal/arm/`, `hal/cadence/`,
  `libraries/platform/serial-port/`, `libraries/platform/usb/`,
  `platforms/aarch64-kernel/`

## Context

Everything here has run in QEMU and on simulated chips. No real Raspberry Pi has run it.

Decision 0246 made each part of a Pi start in one call. A program still bound interrupt
numbers, listed its parts to the loop, stood still while it asked the firmware for the
heat, read a UART character by character, and ran two objects for one keyboard.

The person this is for has a Pi 3 and a device in mind: a parcel counter, a scale's
display. They never want to see an address, an interrupt number or a DMA offset. The
owner's words: "take fine-grained protocol work and expose it with a refined modern easy
to consume API. the underlying layers also need to look beautiful, but they may then have
a different target consumer. it's important for each library to understand its user." The
rest of this record is Claude's reading.

Such a device runs for months in a closed box. So each part answers one more question
than whether it works: what does the person see when it does not?

## Alternatives

- **Parts named to the loop**, `computer.run(work, usb, scale)`: static composition, which
  this project prefers. It costs less in each round (item 2). But a part that is left out
  waits for ever, and says nothing. A `run` that refuses such a program needs the same
  list at run time. `exec::run` over a `pi::board` stays, for who wants it.
- **A silent firmware throws.** Then one lost answer ends the task that shows the heat,
  and the screen keeps the last value as if it were true. Or each program has a `try`, a
  flag and a pause, since a handler cannot wait.
- **A bad line is told to the reader**, as an error or a value. Then the short loop is
  wrong for every program with a cable. For a scanner it is the other way round, since a
  person stands there who can scan again (item 6).
- **A rule for silence**, by which the port drops the first line after a pause that is
  longer than the time between two lines, since the cable may have been out. It was built
  and does not protect: a cable that is out between two lines and back within the next
  leaves a shorter pause than that. A protection that only seems to be one is worse than
  none (item 10).
- **The serial port in `hal/arm`.** Then `bcm2835` and `cadence` depend on it for a
  concept that names no hardware.
- **`usb::keyboards` with its sockets inside.** It made `close()` 352 bytes larger in each
  program with sticks beside its keys (measured on a prototype).

## Decision

- **1. `pi::computer<StartUp>` is what the user holds**: the board, the timers, the
  interrupts and the loop. `pi::board` is for who writes a start-up or a driver, and each
  part takes either. A start-up is a clock, a sleep, a kind of memory and four functions
  (`pi::start_up`). That of vtr's own image is a header of its platform, which only an
  image that includes it pays for. `hal/raspberry-pi` does not know the platform.
- **2. A part takes its seat when it starts**, and leaves it at its end. Its interrupt is
  bound, opened after each poll, and shut with it. A part whose interrupt cannot be bound
  does not start. A round of the loop with three idle parts is 318 instructions, against
  110 when each is named (`raspberry_pi_bench`, Clang, x86-64, by `insn.py`). A seat is 56
  bytes, and nothing on a `pi::board`.
- **3. An answer of the firmware is a value**, which is known or not. By decision 0096
  item 4 it is an outcome that the caller's control flow handles: a device meets a silent
  firmware and goes on. `known()` is false within a second, or two when the firmware has
  just come back. Each question is a new one, from a buffer that always carries the same
  request, so a late answer is a right one, or harms none. Nothing asks by itself.
- **4. The screen is one object**, `pi::screen` for pixels and `pi::text_screen` for a
  page of text. The order of the colors and the length of a line are read from the
  firmware's answer.
- **5. `usb::any_keyboard` and `usb::any_scanner` need nothing beside them**, and are for
  a program with nothing else on its USB. A taker of `usb::sockets` that has work of its
  own says so (`runs_in_sockets`), and the sockets run it: a network socket is one.
- **6. A scanned line is whole, or read_line() says that it is not**, in its turn. Each
  scanner has its own line until its Enter, so two never mix. A report that was lost, a
  key with no character here, a scanner pulled out in the middle, the first line after a
  scanner is plugged in: each gives `damaged`. After a line that lost its Enter, what
  comes up to the next Enter counts as its rest, unless it is the same code once more:
  that was scanned again (decision 0277). `missed` is a loss while nobody was known
  to scan, often of nothing. `stats().faults` counts the faults that nobody is told of. A
  program that asks for a scan again shows a number that it has already, and does not
  count it again.
- **7. `serial::port` gives whole lines**, drops a line of which something is seen to be
  missing or wrong, and counts it by its reason. After a drop it begins behind the next
  line end. It stands on `serial::receiver`, three functions of a UART's driver: its baud
  rate, its interrupt, and the next character with its flaw.
- **8. The time in a line comes from the baud rate**: `line_pause()` is 100 ms, or four
  characters when these take longer. It is the pause after which a line is given up, and
  the silence after a start before which a line is not trusted. The two are one value
  because they answer one question: how long may a device stop in the middle of a line? A
  person at a terminal gets a longer pause by name. Only a look that finds the UART empty
  tells of a pause: a PL011 keeps characters for a while before it interrupts, so the time
  between two looks is not that between two characters.
- **9. What waited in a UART at a start is thrown away and told as a loss**, and so is a
  flaw from before it. A receiver keeps the flags of its chip until `take()` told them,
  also over its own set-up and while nobody listens. A character that comes in the middle
  of the set-up may vanish without a flag. The rest of its line comes at once, so it falls
  into the silence of item 8 or waits at the start, and is dropped.
- **10. What the wire does not tell is said where the promise stands**: a cable plugged in
  while the device sends, a plug that is loose for less than `line_pause()`, a character
  damaged into another good one. What helps is in the program: with a device that sends
  all the time it believes a number that came in two lines in a row, and the example does.
  A device that sends once needs a check sum or lines of a fixed length. A fault at the
  end of a line costs the next line too, since a damaged LF behind a good CR may be the
  first character of a line.
- **11. A value on a screen is shown while it is true.** The examples take the heat and
  the weight away when nobody knows them any more, and show nothing that is no weight.
- **12. A watchdog takes a duration**, never fires before its time, and refuses one that
  it cannot count. `pi::watchdog` has it without an address.
- **13. `write()` sends all of a text or throws**, and the loop goes on meanwhile. It ends
  when the last character has left the pin, since a short question lies in the UART's
  memory at once and would end well with a UART whose clock is off. The program's timers
  tell it when to look again, by the baud rate, so a driver gives three functions
  (`serial::sender`) and no interrupt. The text is borrowed until the end (decision 0119).
  A UART that sends nothing for 128 characters and `line_pause()` more is an
  `io_failure`: the longest time that a full one needs before it takes the next character.
- **14. `ask()` is one call**, since each part of it can go wrong in a program, and a
  wrong weight looks like a right one. **A question goes out only on a quiet wire that
  owes nothing.** The port, not the task, keeps until when the question before may be
  answered: its task may be gone, or the port started anew, while the answer is still to
  come. Then all that comes is thrown away until nothing has come for `line_pause()`: old
  lines, the second line of an answer, an ETX or a prompt behind a line's end. That costs
  a program which asks again at once a tenth of a second for each question, and one that
  asks once a second nothing. The alternative, to take the first line at once, gave the
  weight of one parcel to the next. Behind a question that had no answer, the first line
  pays nothing, and the patience is waited out: else one late answer gives each parcel
  from then on the weight of the one before. What is owed ends after 10 s at most, a
  choice that was not measured on a device: who asks with `duration::max()` means "until
  it answers", and not that no label is printed after it. A wire that is never quiet is a
  failure of its own, since its cure is another than that of a silent device; that a
  device is silent is an outcome. What no port can tell: an answer that comes later than
  its patience, a second line later than the pause, a line that the device sends unasked
  behind the question, and an echo. Tasks that ask or write take turns in the order in
  which they came, and a question's turn ends with its answer or its patience: two tasks
  that ask one scale is what a person writes. A `read_line()` beside an `ask()` panics,
  since a line does not say for whom it is.

### What each costs

Sizes are of 64 bits (GCC, on the simulated Pi).

| | bytes in the object | allocates |
|---|---|---|
| `pi::computer` | 1,664, of it 256 the board | nothing |
| a question to the firmware | 64 in the frame that asks, no frame of its own | nothing |
| `pi::screen` | 256 | nothing; the picture is the firmware's memory |
| `pi::text_screen<640, 360>` | 4,032, with its cells | nothing |
| `pi::serial_port` | 512 with its seat, of it 256 for lines | nothing; `read_line()` has no frame. A frame for each `write()` (272 bytes with Clang, 552 with GCC) and each `ask()` (440 and 1,040) |
| `usb::any_scanner` | 1,328 | frames for the sockets, each scanner and each hub, two for each line read; buffers of 2 KB |
| `usb::any_keyboard` | 4,840 | as the scanner |
| `pi::watchdog` | 24 | nothing |

`usb::sockets` with takers that do not ask to be run is the same size as before in every
section (`kernel_guides_desk_demo` and the note demo): the object has not grown, and there
is no task and no allocation more. Its `run()` has 16 bytes of code more, which lie in
padding there: a test that lets `any_scanner` and `any_keyboard` begin again after a
`close()`. Two repairs cost every program that has the part: `hub_watcher::look()` is 480
bytes larger, for the plug-in that it lost, and `dwc2::host::split_ended()` 104, for the
lost packet that it passed over (the note demo, Clang, AArch64).

## Consequences

The example, a parcel counter with a screen and the box's heat, is a screenful and boots
on QEMU's Pi (`kernel_parcel_counter_qemu`); the display of a scale is a second one
(`kernel_scale_display_qemu`).

A paint can cost a scan. A slow scanner behind the 3B's hub is read in two halves, and the
second may not come late. When the program paints between them, a digit can be lost, and
the person is asked to scan again. When nothing was lost, nobody is asked (decision 0277).

A printer that says "wait", by XON and XOFF or by a wire, is not heard: `write()` knows no
flow control.

A pause is seen when the loop looks. A loop that stands still while a cable goes out and
comes back in a line sees no pause, and gives a line without its middle.

A restart after a crash is not here: vtr's image switches the Pi off, which ends the
watchdog too.

We revisit item 2 when a program's rounds are what it spends its time on, and item 8 when
a device pauses for longer in a line and somebody has to find out why it shows nothing.

## Evidence

Each part has its test on the simulated Pi: `raspberry_pi_computer_test`,
`raspberry_pi_screen_test`, `raspberry_pi_serial_port_test`, `raspberry_pi_watchdog_test`,
and the whole counter in `raspberry_pi_parcels_test`, where each split transaction of a
scan is lost in turn. `raspberry_pi_scale_test` pulls the scale's cable. The scanner's
rules are in `usb_any_scanner_test`, the port's in `serial_port_test` and
`serial_port_fuzz`, and each receiver passes the contract of
`vtr/serial/testing/contract.hpp`.

What the readers and the runs found shaped items 3, 6 and 8 to 11. A first model of the
serial line had no time in it, and four ways to a wrong weight passed it. With time, a
cable and stops in the model, the fuzz target found each of the four when its old rule was
put back, in 2 to 21 seconds. That model took its gaps from the times of the looks, as the
port did, and so agreed with a port that refused good lines at 1,200 baud. It takes them
from the arrival now, and requires each undisturbed line.

Only a real Pi can answer: whether the mailbox interrupts as the devicetree says (bank 0,
number 1; the BCM2835 manual does not describe the mailbox); how the firmware fits 640 by
360 to a display; how fast its memory takes a picture; the power supply's bits under load;
a slow scanner behind the 3B's own hub, whether that hub gives a report in two parts, and
what the controller then says (decision 0277); the PL011 at the header while the firmware
gave it to the radio; whether a UART says that it is at rest (PL011, mini UART, Cadence)
only when the last stop bit is out, and never for a moment between its memory and its
shift register, where a `write()` would end one character too soon; the watchdog, which
QEMU's Pi answers by starting again at once.
