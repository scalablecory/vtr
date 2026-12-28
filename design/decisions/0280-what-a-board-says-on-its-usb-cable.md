# 0280: What a board says on its USB cable

- Status: proposed
- Date: 2026-12-28
- Phase: 12m
- Governs: `libraries/platform/usb-device/`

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

## Decision

1. **Four layers, each with its user.** `device_controller` is what a driver's writer
   fulfils: whole packets, no registers. `usb_device::device` answers chapter 9 over it.
   `usb_device::serial` is a function on that. A board's list has a part that joins the
   three.
2. **The program never waits for a reader.** Text is kept, 1,024 characters. The oldest
   lines go first, and the reader finds a line with their number at their place.
3. **Who reads is seen by what the computer takes.** While nobody reads, an empty packet
   lies ready; when it is taken, a program there has opened the port. DTR that falls ends
   it at once. A packet that lay for over a second and is taken then means a new reader.
4. **100 ms pass between a reader and the first text.** Linux opens a port with its echo
   on, and would send the text back until the terminal has switched that off.
5. **A request that cannot be trusted is refused.** When a new setup packet comes and a
   packet of the request before it was still out, the driver takes that back. When it went
   meanwhile, the host may have taken it for the new answer. The driver says so, the
   device refuses the request with a STALL, and the host asks again. A request without
   data is obeyed all the same: a host that took an old empty packet for its end holds it
   for done, and no refusal reaches it. A packet that had gone before the driver looked
   is how a request ends when the program is a little late, so it raises no doubt.
6. **Requests are answered by the loop, not by the interrupt.** Decision 0276 keeps every
   interrupt of the Pico 2 masked and wakes the loop. Serving the control endpoint from
   the interrupt would let a program stand still while the computer meets the board. It
   would cost two contexts that share the endpoints and the text's state, with a guard
   around each `add()`, in every program that has the part.
7. **The default numbers are pid.codes' test numbers**, 1209:0001, and the name says so.
   They must not go out on a device that is given away. Whoever does that gives their own.

## Consequences

- A computer that takes packets with no program at its port loses what was said meanwhile.
  Linux does not (its driver reads while the port is open). Windows was not tried.
- After a reset of the bus the last packet may come twice. The other answer, never twice,
  could lose one, and a lost line is worse in a log than a double one.

## Evidence

- `usb_device_wire_test`: the judge, with devices that have one flaw each.
- `usb_device_test`: items 1 and 5. `usb_device_serial_test`: items 2 to 4.
- `usb_device_fuzz`: a host that does anything, and each character read or counted.
- USB 2.0 chapters 5, 8 and 9; USB CDC 1.2; PSTN 1.2.
