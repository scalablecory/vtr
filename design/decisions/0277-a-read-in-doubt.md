# 0277: A read in doubt

- Status: proposed
- Date: 2026-12-27
- Phase: 12m
- Governs: `hal/dwc2/`, `hal/raspberry-pi/`, `libraries/platform/usb/`

## Context

Everything here has run on simulated chips. No real Raspberry Pi has run it.

Behind a Pi 3's hub a slow scanner is read by split transactions, in two halves. When the
second half comes late, the hub has dropped what the scanner may have said. The driver
told that as a report that was lost, and a person was asked to scan again, also when the
scanner had said nothing at all (decision 0273, "A paint can cost a scan"). What a person
should have: a counter that asks again only when something was lost. What must never
happen: a number with a digit missing that passes for a whole one.

A device puts a data PID on each packet, which changes when it hears that the packet was
taken. So the next packet says what happened to the one before. With P for the PID that
the host waits for:

| The device | The host saw | The next packet has | Lost |
|---|---|---|---|
| had nothing to say (NAK) | no answer, or a late one | P | nothing |
| was never asked: the start split was lost | no answer | P | nothing |
| sent a report that the hub heard broken | no answer, or a late one | P, the same report | nothing |
| sent one, and did not hear that it was taken | no answer, or a late one | P, the same report | nothing |
| sent one, and heard that it was taken | no answer, or a late one | the other | that one, and the next, which the controller drops for its PID |
| sent one, and did not hear that it was taken | the report | the other, the same report | nothing: a repeat |
| never changes its PID (it is broken) | the report | the other, a new report | that one: the first looks like a repeat, the second is told |
| is halted | STALL | DATA0, after the halt is cleared | not known: told as lost |
| was pulled out | no answer | none comes | not known: a line begun is told as damaged |
| any of the first five, twice, with no packet between | two reads that failed | P after none or two | not known: told as lost |

An answer of "nothing to say" between two reads settles nothing: the PID stays as it is.

## Alternatives

- **Ask the device what is down now** (GET_REPORT, or SET_IDLE so that it repeats
  itself). It would settle a doubt at rest. Many scanners stall it or answer wrongly, and
  a wrong "nothing was lost" is the one answer that may not be.
- **Clear the endpoint's halt**, so that both begin at DATA0. It forgets the one thing
  that tells.
- **The driver settles it alone** and gives a read an end only once it knows. A read would
  then hang for as long as nobody scans, and what is being shown would say nothing of it.
- **Serve the splits in the interrupt handler.** It keeps the second half from being late,
  and is the dear cure: it moves half of the driver into a handler. The doubt stays for
  answers that the wire loses. Not built.

## Decision

- **1. A read in doubt still fails.** It ends with `io_failure`, as before, and the pipe
  says `in_doubt` beside it. A reader that knows nothing of doubts (a hub's, a network
  adapter's) treats it as a loss, which is right.
- **2. The next packet settles one doubt.** A read that succeeds: nothing was lost. One
  that ends with `io_failure` and `in_doubt` no longer set: a packet was, and this one.
- **3. Two doubts are a loss.** After two with no packet between them the PID is the same
  whether both lost one or neither did. The reader counts, since only it knows what came
  between (`usb::typed_lines`).
- **4. A repeat is no failure.** A packet that comes again with its old PID is dropped,
  and its read ends as one that brought nothing. It leaves a doubt, so that a device that
  never changes its PID is found.
- **5. A halt ends a doubt as a loss.** Both sides begin at DATA0 after it.
- **6. A canceled read may be in doubt too.** The pipe keeps that for the next one.

Only `dwc2` sets `in_doubt`. xHCI and OHCI keep the PID in the controller, and their
errors stay errors.

## Consequences

A scan after a disturbance at rest is on the list at once. Before, it was asked for again
although it was whole.

A single loss still costs what it did: the report, and the one after it.

We revisit item 3 when a device shows that it is asked in vain too often.

## Evidence

`dwc2_doubt_test` runs each row of the table, and every order of three of nine fates of a
read, with a report or none before each of five reads: 23,328 runs, in none of which a
report was missing without the reader knowing. `raspberry_pi_parcels_test` harms each
split transaction of two scans in turn, singly and in pairs, with one scanner and two.

The model of the hub had an error that hid the row "heard that it was taken": an answer
that was lost on its way to the controller was kept for the next read, as no hub does
(USB 2.0, 11.18: a transaction translator drops it at the frame's end).
