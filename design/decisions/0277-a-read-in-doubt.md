# 0277: A read in doubt

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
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
| did the same, and puts a newer report in its place (it is broken) | no answer, or a late one | P, the newer report | that one, and no host can see it |
| sent one, and heard that it was taken | no answer, or a late one | the other | that one, and the next, which the controller drops for its PID |
| sent one, and did not hear that it was taken | the report | the other, the same report | nothing: a repeat |
| never changes its PID (it is broken) | the report | the other, a new report | that one: the first looks like a repeat and is a doubt, each after it is told |
| was asked, or was not: the start split overran its frame | an overrun | P, or the other | nothing, or that one and the next: the core does not say whether the split went out |
| is halted | STALL | DATA0, if it went back when the halt was cleared | not known: told as lost |
| is halted, and did not go back (it is broken, or refused the clear) | STALL | the other | that one: told as lost |
| has just been plugged in, and did not begin at DATA0 (it is broken) | nothing yet | the other | that one: told as lost |
| was pulled out | no answer | none comes | not known: a line begun is told as damaged |
| any of the first six, twice, with no packet between | two reads that failed | P after none or two | not known: told as lost |

An answer of "nothing to say" between two reads settles nothing: the PID stays as it is.

## Alternatives

- **Ask the device what is down now** (GET_REPORT, or SET_IDLE so that it repeats
  itself). It would settle a doubt at rest. A scanner may stall it or answer wrongly,
  which nobody here can measure, and a wrong "nothing was lost" is the one answer that may
  not be.
- **Tell a scanner by its speed**, and take what it types a second after a lost Enter for
  a new line. It fails for a scanner that pauses in a code, as one that sends by radio
  can: with a report lost before the pause, the rest of the number passes for a whole one.
- **Clear the endpoint's halt**, so that both begin at DATA0. It forgets the one thing
  that tells.
- **The driver settles it alone** and gives a read an end only once it knows. A read would
  then hang for as long as nobody scans, and what is being shown would say nothing of it.
- **Serve the splits in the interrupt handler.** It keeps the second half from being late,
  and is the dear cure: it moves half of the driver into a handler. The doubt stays for
  answers that the wire loses. Not built.

## Decision

One rule: **a packet is dropped in silence only when the packet before it was surely
received on this pipe since its last reset. Everything else is a doubt, and a doubt is
told until a packet settles it.** In the driver it is one function, `judge`
(`vtr/dwc2/detail/doubt.hpp`), the only writer of the pipe's `settled` and `in_doubt`.
From it follow:

- **1. A read in doubt still fails.** It ends with `io_failure`, as before, and the pipe
  says `in_doubt` beside it. A reader that knows nothing of doubts (a hub's, a network
  adapter's) treats it as a loss, which is right.
- **2. The next packet settles one doubt.** A read that succeeds: nothing was lost. One
  that ends with `io_failure` and `in_doubt` no longer set: a packet was, and this one.
- **3. Two doubts are a loss.** After two with no packet between them the PID is the same
  whether both lost one or neither did. The reader counts, since only it knows what came
  between (`usb::typed_lines`). Two that it sees in one look count as two.
- **4. A repeat is no failure.** After a packet that surely came, one with the other PID
  is that one again: it is dropped, and its read ends as one that brought nothing. It
  leaves a doubt that the reader counts, so that a device that never changes its PID is
  found. After anything else such a packet is a loss.
- **5. A pipe begins in doubt.** After a start, and after a halt, both sides should be at
  DATA0, but nobody has seen that the device is. The first packet settles it. A device at
  DATA0 costs nothing. The halt itself is told as a loss. If the device refuses to have
  its halt cleared, it is still halted, and the next read says so, or it goes on with its
  old PID, and the first packet says so.
- **6. A canceled read may be in doubt too.** The pipe keeps that for the next one.
- **7. Two readings that agree are a line.** After a scan that lost its Enter, and was
  told so, what comes next still counts as its rest (decision 0273, item 6), but for one
  case: the same characters once more, six or more, nothing lost among them, and an Enter.
  Then the person has scanned again, and that is the line. A loss that takes one Enter
  leaves the number before it whole, so whoever is asked scans once more, not twice.

Only `dwc2` sets `in_doubt`. xHCI and OHCI keep the PID in the controller, and their
errors stay errors.

## Consequences

A scan after a disturbance at rest is on the list at once. Before, it was asked for again
although it was whole.

A single loss still costs what it did: the report, and the one after it.

A person is still asked in vain when two reads are in doubt with no report between them,
or when one is before a scanner's very first report. On a bus that harms one split in
2,000, with 12 scans of 8 digits a run and 200 runs, the program asked 183 times for 1,147
harms and took 2,274 of 2,400 scans. With the driver before this record it asked 455 times
and took 2,017. Splits served in the interrupt handler would end only the late ones among
what is left.

A device has to keep a report until it hears that it was taken (USB 2.0, 8.6). One that
does not, and sends a newer one with the same PID, loses a key that no host can tell of.
A number has a check digit where that matters.

A hub may give a report in two parts, when it crosses the end of a microframe: the first
with the PID MDATA. Neither Linux's `dwc2` nor FreeBSD's `dwc_otg` looks for that on an
interrupt endpoint, and no public text says what the core reports. If it hands over the
first part alone, the report is short: `hid::keyboard` counts it as `bad_reports`, and
the scan is asked for again. If it calls the PID wrong, that is a doubt or a loss. Neither
gives a wrong number. Not handled, since nothing here can show it; a real Pi has to.

Item 7 passes half a number in one case: the number is six characters or more, then what
was lost, then the same characters again to its end, and whoever types it stops for a
second just there. With one key lost, a number of 13 digits is so once in a million,
before the stop and the loss are counted. We accept that. Somebody who scans another
parcel first, or a code of five characters or fewer, is asked a second time as before.

We revisit item 3 when a device shows that it is asked in vain too often.

## Evidence

`dwc2_doubt_test` runs the rows of the table, and every order of three of eleven fates of
a read, with a report or none before each of five reads: 42,592 runs, in none of which a
report was missing without the reader knowing. `raspberry_pi_random_scans_test` scans
random codes while the bus is harmed at random, halts, unplugged scanners and ones whose
PID never goes back among it, and reads no number that nobody scanned: 60 runs in the
test, 300 tried. An earlier form of items 4 and 5, which took a pipe to be sound at its
start and after a halt, gave a number without its first digits at the eighth run.
`raspberry_pi_parcels_test` harms each split transaction of two scans in turn, singly and
in pairs, with one scanner and two. In its case "whoever is asked once scans once more",
somebody scans three parcels and scans again when asked: whichever split is lost or late,
that is once at most. `usb_any_scanner_test` cuts a number of 20 digits at each of them.

The model of the hub had an error that hid the row "heard that it was taken": an answer
that was lost on its way to the controller was kept for the next read, as no hub does
(USB 2.0, 11.18: a transaction translator drops it at the frame's end). It had two more: a
scanner that was plugged in again behind the hub kept its old PID, and a control packet
that failed between the hub and the device was gone, where a hub sends it again by itself
(11.17.1).
