# 0280: What a board says on its USB cable

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
- Date: 2026-12-28
- Phase: 12m
- Governs: `libraries/platform/usb-device/`,
  `hal/rp2350/include/vtr/rp2350/usb_device.hpp`,
  `hal/pico2/`, `platforms/rp2350-pico2/`

## Context

Somebody has a Pico 2 and one cable. Its text comes out of two pins, so they need an
adapter that they do not have. The chip has a USB controller, and every computer has the
driver for a serial port on USB (CDC-ACM). The tree has the host's side of USB and none
for a device.

The program must not depend on the computer: a cable may end in a charger, and nobody may
have a terminal open. What somebody needs most is the text of a panic, which comes when
the program can do nothing any more.

## Alternatives

- **Text that waits for the computer**, as a UART's waits for its wire: a program that
  runs with a terminal and stands still without one.
- **Text that is dropped when nobody reads**: the first lines are never seen, since a
  terminal opens a second after the start.
- **DTR says who reads.** Terminals on Windows need not set it, and then the board is
  mute.
- **A driver that knows CDC**, all in one: DWC2's device mode and CDC-ECM want the same
  requests answered again.

For item 13, the echo. The harm that each cures is rare, and a script that writes lines
with CR LF is common, so each was tried with one: 60 times the same line, 200 lines at
once, and 50 lines that wait for their answers.

- **To hear nothing for a time after an opening**: it does not know how late an echo is.
- **To compare what comes with the board's own words**: 5 of 60 lines were heard, 17 of
  200, and the 50 answers took 4,951 ms. A script repeats what the board shows of it.
- **To go by the end of a line**: Linux sends an LF back as CR LF, a terminal's Enter is a
  CR, and so CR LF would be an echo. A script's line ends so too: 0 of 60 were heard, 4 of
  200, and the 50 answers took 5,051 ms. What the board said cannot be told from what was
  typed by any look at the text. Only the question can, which nobody types.
- **The question alone** (item 13): 60 of 60, 200 of 200, and under 300 ms.

## Decision

1. **Four layers, each with its user.** `device_controller` is what a driver's writer
   fulfils: whole packets, no registers. `usb_device::device` answers chapter 9 over it.
   `usb_device::serial` is a function on that. A board's list has a part that joins the
   three.
2. **The program never waits for a reader.** Text is kept, 1,024 characters. The oldest
   lines go first, and the reader finds a line with their number at their place.
3. **DTR says who reads, and for a computer that never set it, what the computer takes.**
   Each request that sets DTR is a reader who comes, also when it was set already, since a
   port may be closed without clearing it. DTR that falls ends it at once. For a computer
   that has not used DTR, an empty packet lies ready while nobody reads; when it is taken,
   a program there has opened the port. Once DTR was used and fell, an empty packet that
   is taken soon says nothing: Linux clears DTR first, and ends the reads that it has
   queued after that. One that lay untaken for 100 ms and then went is a reader, since
   queued reads take what lies there at once. After one that went sooner the next is laid
   100 ms later, and after ten in a row none, until DTR rises or the bus is reset: that
   computer reads all the time, with or without a program. This needs no knowledge of any
   system.
4. **100 ms pass between a reader and the first text.** Linux opens a port with its echo
   on, and would send the text back until the terminal has switched that off. Text that a
   reader does not take within 50 ms is taken back, and an empty packet lies in its place,
   so that the next reader has the pause too. That packet has a second use: when the
   acknowledgement of what was taken back was lost, the computer drops the next packet as
   a repeat, and it is this one and no text. One who comes when nothing was said since
   the last left, and who does not set DTR, cannot be seen, and gets no pause.
5. **A request that cannot be trusted is refused.** When a new setup packet comes and a
   packet of the request before it was still out, the driver takes that back. When it went
   meanwhile, the host may have taken it for the new answer. The driver says so, the
   device refuses the request with a STALL, and the host asks again. A request without
   data is obeyed all the same: a host that took an old empty packet for its end holds it
   for done, and no refusal reaches it. A packet that had gone before the driver looked is
   how a request ends when the program is a little late, so it raises no doubt. An answer
   belongs to the setup packet that was told last, and the driver looks for a newer one
   before and after it makes the answer ready: the host's next token is microseconds away,
   so what was made ready is gone again by then. A number in each call would say no more.
6. **Requests are answered by the loop, not by the interrupt.** Decision 0276 keeps every
   interrupt of the Pico 2 masked and wakes the loop. Serving the control endpoint from
   the interrupt would let a program stand still while the computer meets the board.
   Without it the program may be away for 10 ms after a reset and 50 ms for a request (USB
   2.0, 9.2.6), and as long as it likes once the board is met. The interrupt would cost
   two contexts that share the endpoints and the text's state, with a guard around each
   `add()`, in every program that has the part.
7. **The default numbers are pid.codes' test numbers**, 1209:0001, and the name says so.
   They must not go out on a device that is given away. Whoever does that gives their own.
8. **The setting of an interface can be chosen again**, although there is only one. USB
   2.0 lets such a device refuse (9.4.10). It obeys, since a host may ask without need:
   halts end and toggles begin with DATA0 (9.1.1.5), and what was to be sent goes on.
9. **For a slow reader the program is held for 2 ms at once and a fifth of its time**, and
   then the oldest text goes. Without any hold, a page of text said at once would lose its
   beginning with a terminal that reads well. A longer one would be a gap in a sound of
   the same list, or a watchdog's restart: text is worth less than either.
10. **After the program's end the port goes on**, a panic's end too, so that a terminal
    opened later shows why. The start-up asks the part that takes text whether it wants
    that; a program whose list has none has the same code as before (`pico2_blink`
    differed in two bytes, the line numbers of two checks that had moved). The processor
    does not sleep then. The pins are at rest before the first word, that of an
    exception's trace too. A part that panics or faults while it says the last words is
    asked no more, and the lamp goes on. A fault within the report of a fault is beyond
    help: the processor stands still.
11. **A panic's words outlive the watchdog's restart.** Else a program that panics soon
    after each start comes and goes, and nobody learns why. They lie in memory that no
    start-up clears, with a mark and a sum, since that memory holds noise after power-on.
    The program that begins next says them before its own.
    - Only that next program forgets them, once a computer has taken them. The one that
      ends does not, although a terminal shows its words: the watchdog takes the port a
      moment later, and the terminal that is opened again would show nothing.
    - 500 characters with the line that announces them. A longer text keeps its beginning,
      with a mark at the cut: a trace begins with the exception and the innermost calls.
    - Of several ends that nobody has read, the first is kept: it is the cause.
    - They carry the first four bytes of the image's build id. Another build says them as
      another program's, and its own end replaces them.
12. **What somebody types is given as a line, by value, or as a key.** `read_line()` gives
    up to 80 characters with no room from the caller, `read()` a byte. `serial::port` (a
    UART) gives its lines into room that the caller has: its user speaks to a chip or a
    program whose lines have a known length, and holds several buffers. Here a person
    types, so 80 is enough for everybody, and a view of a room that is used again is the
    mistake that a beginner makes. A line is 82 bytes in the task's frame.
    - The board shows what is typed, since a terminal shows nothing by itself. A password
      cannot be hidden, and nothing promises it.
    - A line that is too long is told at once and never given in part. An empty one is
      given: "press Enter to go on" is a program.
    - The part that says and the part that hears are one, `usb_text`, for it is one cable
      and one port, and a list with two parts would let somebody choose the second alone.
      The hearing is called through a pointer that the first read sets, so a program that
      only says has 352 bytes for it and no reader (`pico2_hello`, GCC 16.1). Some of them
      look at the last byte of each packet that is thrown away while nobody listens. It
      tells whether the first line that is read has lost its beginning. Without it,
      everybody who typed before the first read, which everybody does, would have to press
      Enter first. The alternative, a second part `usb_keys` beside `usb_text`, would make
      it all 0, and "why does it not hear me?" the first question of whoever forgot it.
13. **The port is asked whether it sends back what it gets**, by a program that reads:
    SOH and STX, which no terminal shows and no person types. Linux opens a port with its
    echo on. The board's own words would come back as commands, and what the board shows
    of them would go in circles.
    - It is asked each time DTR is set, also in a port that is open: `stty` opens it, and
      so may have switched the echo on.
    - It is asked once more when 30 lines have ended within a second, and at most once in
      a second. That ends a circle. A script that is so fast waits 100 ms and loses
      nothing.
    - **What it cannot see: a program that switches the echo on in an open port without
      opening it anew.** The board hears up to about a hundred of its own lines, then goes
      deaf and says so. So a word that the board prints should not be a command that does
      harm; the guide says it too. An echo that adds no CR, which Linux's does, and that
      takes more than some 30 ms stays below 30 lines a second, and goes on.
14. **Two rules say what is lost, and nothing else is.**
    - Nothing is heard before the question of this opening is answered, whoever was away
      meanwhile. By an echo: the port is deaf until it is opened again. By 100 ms without
      one, and 20 ms without a packet: it is heard, with what came until then.
    - Whatever throws a byte away makes its line one that has lost something. It is not
      given, however much of it comes later, and only its end or a port that closed ends
      that: "do not delete" never becomes "delete".
15. **What is typed waits for 5 s after the last read ended**, and then is thrown away and
    told. A program computes between two reads, and a computer waits up to 30 s with the
    end of a terminal whose text nobody took (Linux). What is older when the next read
    begins is thrown away then: a program that computes for 20 s without a look at the
    cable does not obey a command that was forgotten meanwhile. The same holds for a read
    that waits while another task computes. Time in which the processor slept does not
    count, so the computer tells the part when it woke (`woke()` in `parts.hpp`).

The states of what is typed. The port is *closed*, *asked* (no answer yet), *heard* or
*deaf* (it sends back). A line is *whole* or *cut* (it has lost something). "Told" is a
line in the terminal, at the next read.

| Event | Port | What is thrown away, and what is told |
| --- | --- | --- |
| opened, by DTR or by an empty packet that was taken | closed | nothing; the port is asked |
| DTR set again, no closing | heard | nothing; the port is asked again, and the line goes on |
| the same | asked, nothing said before | the same |
| the same | asked after text | what is on its way, up to a pause of 50 ms, told; the port is asked again |
| the same | deaf | the port is asked again; all until the answer goes, told if there is none |
| 30 lines end within a second | heard | nothing; the port is asked again, once in a second |
| the answer comes (an echo) | asked | all that came; told, with the cure; the port is deaf |
| no answer | asked | nothing: what waited is given |
| no answer, the port was deaf | asked again | what came since is told as lost; the line may be cut |
| more comes than waits (64) | asked, nothing said before | nothing: it was typed, and is given |
| the same | asked, text was said before | all of it, told: it may be the board's own |
| the computer does not take the question | asked | after 1 s as "no answer", when nothing was said before; else it waits |
| closed | heard | whole lines are given; the beginning of one goes, untold: nobody is there |
| closed | asked, nothing said before | the same |
| closed | asked after text, deaf | all, told at the next opening unless it was an echo |
| reset of the bus | any | as closed; the packet that waited too, told |
| the computer sleeps | any | nothing; the question's time begins anew |
| the first read, port open | - | what came before is gone; told; its line is cut when it had no end |
| a read ends, another begins within 5 s | any | nothing, also when the first was stopped |
| 5 s without a read | any | what is here and what comes; told; the line is cut |
| a read, begun or waiting, after more than 5 s without a poll | any | the same, up to a pause of 50 ms in what comes |
| `read()` in a line that `read_line()` began | heard | that line; told; its Enter ends it |
| a line of more than 80 | heard | that line, to its Enter; told at once |
| the program ends or panics | any | all that comes, untold |
| room again for what is shown | heard | nothing: the computer waited |
| a halt of the endpoint is cleared | any | nothing |

What stays unseen: an echo that comes later than 100 ms and after a whole line was typed;
an echo that is switched on in an open port without an opening (item 13); and without DTR
a program that leaves in the middle of a line, which the next one ends.

## Consequences

- A computer that takes packets with no program at its port loses what was said meanwhile.
  Linux does not (its driver reads while the port is open). Windows was not tried.
- A packet whose acknowledgement was lost, and that the computer did not ask for again,
  comes twice: after a reset of the bus, or when it was taken back. The other answer,
  never twice, could lose one, and a lost line is worse in a log than a double one.
- A lost acknowledgement may cost a computer one more request, or a second meeting. A
  program that is late then may answer a request with 0 bytes or with an old answer.
- Item 11 assumes that the RP2350's memory keeps its content over the watchdog's reset and
  that the boot ROM leaves that place alone. The datasheet says neither. When it is wrong,
  the sum does not fit and nothing is said.
- A program that keeps a port open with its echo on (`cat /dev/ttyACM0` after a start of
  the computer) makes the port deaf, for a script that writes beside it too, until
  `stty -F /dev/ttyACM0 raw -echo`. The terminal is told so. A script alone that writes a
  line and closes the port is heard: it has gone before the question.
- The two bytes of the question stand in the text of whoever reads the port with a program
  of their own, when the board's program reads: at each opening, and once in a second
  behind 30 lines.

## Evidence

- `usb_device_wire_test`: the judge, with devices that have one flaw each.
- `usb_device_test`: items 1, 5 and 8. `usb_device_serial_test`: items 2 to 4 and 8, with
  a simulated host that does what Linux is documented to do. No real computer has met it.
- `rp2350_usb_device_test`: item 5 at each cycle of a setup packet's arrival, on a model
  of the controller; and a host that goes on while the program is inside a call.
- `pico2_usb_text_test`: items 2 and 9 to 11 with the whole list on a simulated Pico 2, a
  sound and the watchdog beside the text. The start-up's half of items 10 and 11, on
  QEMU's Cortex-M33, which has no USB controller: `pico2_start_served_qemu`,
  `pico2_start_panicked_qemu`, `pico2_start_kept_qemu`, `pico2_start_traced_qemu`, and
  with a part that is broken `pico2_start_faulty_qemu` and `pico2_start_failing_qemu`.
  `pico2_blink_footprint`: a program without it has none.
- Items 12 to 15: `usb_device_typing_test` and `usb_device_typing_states_test`, the
  table's rows; `usb_device_typing_uses_test`, the scripts of the alternatives and an echo
  that comes on in an open port; `usb_device_typing_random_test`, all events mixed,
  against a model that knows of each byte who sent it and whether there was a cause to
  lose it; `pico2_typing_test`, whole programs.
- `usb_device_fuzz`: a host that does anything, and each character read or counted.
- USB 2.0 chapters 5, 8 and 9; USB CDC 1.2; PSTN 1.2.
