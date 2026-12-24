# 0202: NetVSC: Hyper-V's network adapter as a packet device, and how far RNDIS is followed

- Status: auto-accepted (its deviations from [MS-RNDIS] are accepted by the PC's lead,
  whom the owner told to decide; "what is followed", below, says how; implemented before
  the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `examples/web-app/`, `hal/hyperv/`, `platforms/web-host/`

## Context

A Hyper-V guest's network adapter is a VMBus channel (decision 0201). On it, NVSP messages
set up shared memory and carry RNDIS messages, which hold the frames and the adapter's
control requests. [MS-RNDIS] specifies RNDIS; nothing specifies NVSP. The driver has to be
an `io::packet_device`: one that is polled, owns the buffers it is given until it is done
with them, and answers exhaustion at once. The host is untrusted, and no Hyper-V host is
at hand, so where the sources differ the driver must work with each.

## Alternatives

- **A send buffer**, as Linux and FreeBSD have beside direct sends: small frames are
  copied to memory shared once, and several travel in one packet. That saves the host
  mapping the guest's pages for each frame. It costs a copy, megabytes of memory, and a
  second path to test. What it gains shows only on a real host.
- **Frames received in place**: hand out leases that point into the receive buffer. That
  saves a copy, but the host can write to that buffer at any time, so a frame could change
  after its checksum was verified. It also holds back the host's buffer for as long as the
  application likes.
- **Several channels** (subchannels, with a hash of the flow choosing one). A single core
  has no use for them.
- **Offloads** (checksums, segmentation, coalescing). `packet_capabilities` can express
  some. They are left for when the driver has run on a real host and there is something to
  measure.
- **An untagged device only.** Tagged frames would then have to be refused, which the
  packet contract does not allow.

## Decision

- **1. One core, one reader.** `netvsc::poll()` alone reads the channel, after the bus and
  the channel interrupts in the event loop. One `receive` waits at a time.
- **2. Sends are direct and copy nothing.** A packet lists the guest memory of the RNDIS
  header, in a 64-byte slot that never crosses a page, and of the frame. The lease stays
  with the device until the host completes the packet. Hyper-V wants all of the RNDIS
  header in one range and drops the frame otherwise (Linux commits 41a6328b2c55 and
  4f98616b855c). No send buffer is offered ("Without a send buffer", below).
- **3. Received frames are copied once, to the caller's lease,** from a receive buffer of
  at most 15 MiB, which older hosts require. A message's header is copied out first and
  checked as a private copy, so the host cannot change what was checked.
- **4. What the host names is checked against the device's own state:** a range against
  the receive buffer and the size of its parts; an offset and length against their
  message; the buffer id, the number of ranges and the RNDIS channel against the packet. A
  frame's transaction id holds its slot and a 31-bit count of the slot's uses. The
  device's own requests have bit 63 set and a counter.
- **5. One packet slot always stays free.** Frames that nobody takes hold their packets,
  up to the slots there are. The free slot is what lets completions and control messages
  behind them be served. Frames beyond the slots are dropped, completed and counted. How
  many slots there are is said to `start`, which is given memory for them; none is in the
  object. `netvsc_slots::most` reckons as many as the ring and the receive buffer can ever
  need, so with it those two are the only limit.
- **6. 802.1Q tags travel beside the frame,** as per-packet information, and are put back
  on arrival. Linux moves tags there on sending, and OpenVMM takes a frame's header to be
  14 bytes. A tag of another kind (0x88a8) stays in the frame.
- **7. Start and stop.** `start` asks one thing at a time: a version, newest first, each
  by itself; the MTU and NDIS version; the receive buffer; INITIALIZE; the address, the
  largest frame, the link; every offload off; and the packet filter last. `stop` waits for
  the frames being sent, clears the filter, says HALT, takes the receive buffer back, and
  closes the channel. Every step has a bound. OpenVMM accepts only this order.
- **8. A failure ends the device.** `poll()` has no caller to throw to, so the failure is
  remembered and the next call throws it. Nothing the host may still use is released:
  `stop()` gets it back by closing the channel. If the host does not close it, the leases
  are dropped unreleased, and the device cannot be used again, unless the host has withdrawn
  the channel: another one leads to a device that knows nothing of the old one's memory.

### Where hosts differ

The simulated host of the tests can do each of these both ways.

| What | Hyper-V, as the guests report it | OpenVMM |
|---|---|---|
| Answer to an unknown version | status 2 | status 0 |
| The length of a received range | the message's, or more | the whole part of the buffer |
| Where a frame starts in its message | any offset | 256 |
| An RNDIS header over two ranges | dropped with status 2 | accepted |
| Transaction ids of received packets | any | the first part's number, 0 included |
| An indication's buffer | outside MessageLength on some older switches (Linux 3946688edbc5) | inside |
| A QUERY without input whose offset is 0 | refused (FreeBSD) | accepted |

A message longer than its range is refused. FreeBSD drops such a frame too, so if Hyper-V
sent them, FreeBSD would lose them. Linux does not compare the two lengths; it only wants
the frame itself to lie within the range.

### Without a send buffer

Linux, FreeBSD and Hyper-V's own UEFI firmware (mu_msvm) always offer one: 1 MiB, 15 MiB
and about 190 KiB. If the host refuses it, all three give the adapter up. FreeBSD alone
goes on without one, when the host accepts the buffer and then names a useless section
size. So nobody is known to have run on Hyper-V's switch without offering one.

What speaks for it: a section index of 0xffffffff means that the send buffer is not used,
and Linux and FreeBSD send that way whenever a frame does not fit a section or none is
free, so the direct path itself is in daily use. OpenVMM's code provides for guests that
offer none.

We offer none until a real host is seen to want it. The buffer would be memory the host
never reads. If one is needed, a buffer of one section would do: 6144 bytes on OpenVMM,
which is the size Linux asks for too, so two pages, a second GPADL, and one more step each
in `start` and `stop`. A switch that insists would show it by not answering INITIALIZE
(`host_timeout`) or by withdrawing the channel.

### [MS-RNDIS]: what is followed

`research/protocols/compliance/ms-rndis.md` has every requirement. A received message is
refused only where the document says so, or where a bound depends on the field. Of the
checks that no guest we read makes, three stay because the text asks for them:

- a PACKET on the control channel, or a control message off it, is an error: "Ensure that
  the message was received on the correct channel" (3.1.5);
- a PACKET whose reserved words are not 0 is an error: "The host and the device MUST treat
  it as an error otherwise" (2.2.14);
- an INITIALIZE reply whose reserved words are not 0 is an error (2.2.9, a SHOULD), and
  ends the start. Microsoft's header calls them AFListOffset and AFListSize. No host is
  known to set them; one that does would be the named peer that a relaxed rule needs.

These input rules are relaxed:

- a frame may start at an offset that is not a multiple of 4 (2.2.14): Hyper-V sends such
  frames, by FreeBSD's account;
- DeviceFlags in an INITIALIZE reply is not checked (2.2.9): OpenVMM sends 1, NDIS's
  "connectionless", where the document has 0x10;
- the channel that NVSP names for a frame may be any number but 1, the control channel's:
  Hyper-V's firmware sends its frames on 2. The document knows no numbers for channels.

**Three deviations are accepted,** a, b and d: the owner, asked on 2026-12-22 to accept
them, told the PC's lead to decide; accepted by the lead. That covers these three and sets
no precedent: the standing delegation in `plan/rules.md` leaves protocol deviations out.

- **a. A QUERY without input has InformationBufferOffset 20, not 0** (2.2.4). Its peers:
  Linux, FreeBSD and Hyper-V's firmware send 20, and FreeBSD notes that Hyper-V refuses 0.
- **b. RESET is never sent** (3.1.5, 3.1.6). If an answer to `start` breaks the protocol
  or does not come, `start` throws, and `stop()` says HALT and closes the channel. Opening
  it again starts afresh. Its peers: Linux, FreeBSD and Hyper-V's firmware send no RESET.
- **d. One bad received message does not end the device.** Once a device is initialized,
  3.1.5 wants HALT after a message of an impossible size, and RESET after one with an
  invalid field, in the wrong state or on the wrong channel. The driver drops that message
  alone, counts it (`stats().receive_malformed`), and goes on. Otherwise one bad frame
  would end the link. Its peers: Linux and FreeBSD drop a bad message and go on.
  Microsoft's own firmware (mu_msvm) does not: it treats one as fatal.

**b is extended to the keepalive.** This is wider than what the owner was asked, and was
decided by the PC's lead on 2026-12-22. The text: "KeepAliveTimer Expiry: The host MUST
issue a REMOTE_NDIS_RESET_MSG message to the device when this timer expires" (3.1.6), and
after an answer that is not a success, "the host sends a REMOTE_NDIS_RESET_MSG message"
(3.1.5.4). Instead the device ends: calls throw `host_timeout` or
`netvsc_error::refused`, and `stop()` says HALT and closes the channel. The reason is b's:
closing the channel is the reset, and no peer sends RESET.

**The KeepAliveTimer itself (3.1.2) is followed,** though none of those guests has one:

- After `keepalive_idle` without a message from the host, the driver sends a KEEPALIVE.
  The document leaves the time to the bus and has 5 s for USB; 5 s is the default. A frame
  or control message counts, the completion of a packet does not: it is VMBus's, not
  RNDIS's, and the document speaks of "control or data traffic from the device".
- The host then has as long again to say something. The document gives no separate time
  for the answer.
- While an answer is missing, other traffic keeps the device going, as it resets the
  timer. A second KEEPALIVE is not sent, since only one request may be outstanding
  (3.1.4). So a host that never answers one, but sends frames, is given up at the next
  silence.
- The time is counted in quarters by one timer, so a received message costs one store and
  no timer is armed for it. A silence is therefore noticed up to a quarter late.
- The timer runs from the end of `start`, not from INITIALIZE's answer: until then a
  request is always outstanding, and each has a bound of its own.
- An answer can be counted on, as far as reading shows. The document says of the network's
  side: "The device MUST respond with a REMOTE_NDIS_KEEPALIVE_CMPLT message" (3.2.5.4).
  OpenVMM's netvsp does, with success, from receive buffers kept for control messages, so
  frames that the guest holds do not delay it. Hyper-V's own switch is not public, and no
  guest we read asks it, but a real host answered each one (below). One that did not would
  lose every idle adapter after 10 to 12.5 s.

### What ends each promise

Each end is one that the simulated host brings about, in a case of `hal/hyperv`'s NetVSC
tests. Nothing survives the end of the device: the next `start` asks for all of it again.

| Promise | Ended by | The case |
|---|---|---|
| The device runs: its receive filter, its buffer at the host, its keepalives | `stop()` | "stopping takes leave in order, returns everything, and the device starts again" |
| | a rescind | "a rescind fails the device; frames being sent come back only after the margin" |
| | a silent host | "a keepalive that is not answered ends the device, after another idle time" |
| | a host that refuses the keepalive | "a keepalive answered with a failure ends the device" |
| `link_up()` | an indication from the host, or the device's end | "the link's state follows what the host says, wherever it puts the buffer" |
| A frame being sent stays with the device | the host's completion, or the end of the channel | "a send completed twice releases one lease, and its slot's next user is safe" |

### On a real host

Windows build 26300, a Ryzen 9 5950X, a Generation 2 VM with one core on the Default
Switch, 2026-12-22, by `hyperv_devices_demo`:

- NVSP 6.1, an MTU of 1500, and `start` without a send buffer: the switch does not insist
  on one. It completed 2.3 million broadcasts of 60 bytes from a probe in about 6 s.
- An idle link for 65 s: 9 keepalives, each answered. The adapter also outlived 20 s of the
  VM's suspension.
- Nothing malformed, unexpected or falsely called invalid: the three checks that no other
  guest makes refused nothing. The composition's image (decision 0207) received 984,000
  frames in one run and 1.9 million in another, and the same holds there. None was dropped.
  The bytes sent were compared with what they should be. Those received were counted, with
  each segment's TCP checksum verified by the stack, and not compared; 256 MiB that an echo
  gave back were (2026-12-23), and nothing differed.
- Of 60 send slots all were in use at times under two bulk transfers, and 282 frames of
  2.7 million were refused; of 128 slots for received frames about 92 were. With `most`
  (item 5) none was refused by the same load.
- NVSP 6.0, 5, 4, 2 (0x30002) and 1 (2), each proposed as the newest by a probe that is not
  kept (2026-12-23): agreed, the link up, a frame sent, and all memory back at `stop`.
- The host can deliver a later frame to Windows before earlier ones, though the ring is
  first in, first out (2026-12-23). A transport must take reordering without loss for normal.
- No keepalive while frames come and go; one each 5 to 10 s once they stop.
- The host repeats our transaction id in its completions of NVSP's set-up, of RNDIS
  control messages and of frames, and our request id in the replies to INITIALIZE, QUERY
  and KEEPALIVE. The driver relies on both. Dynamic Memory does not (decision 0201).
- The switch disconnected and connected again: the link down, then up. The adapter removed:
  the device ends with `closed`, and `stop` returns the receive buffer. One added again
  starts, with another MAC address unless it is given the old one, and its link goes down
  and up once at the start.
- An adapter whose port is put into a VLAN hears nothing from outside it, and is not told:
  the link stays up. A port that is a trunk carries untagged frames as before. No tagged
  frame has been sent or received there.

## Consequences

- An image pays for the driver's code only if it names it. It shares `vtr_hyperv` with the
  bus, whose users link none of that. Its error codes are a domain of their own
  (`netvsc_error`), because a domain's texts are linked whole: in the bus's domain they
  cost every image with VMBus 224 bytes. The next device on a channel does the same.
- A frame sent costs the host a mapping of the guest's pages. If a real host shows that
  this matters, a send buffer is added to item 2, and the measurement decides from what
  size.
- One copy per received frame is paid for safety.
- The memory of the receive buffer is the composition's to size: about 2 KiB for each
  frame that can be waiting. So are the rings. `most` has a cost: 80 pages of headers and
  records for rings of 64 pages and a buffer of 256, where 60 and 128 slots took 4. They are
  taken when the device starts, and most are used only while a ring is that full.
- The driver and the simulated host come from one reading of the sources, so a shared
  mistake would pass every test. Only a real host can show it. One has cleared the
  keepalive, the missing send buffer and the checks that no other guest makes.
- Revisit when someone needs more than one core sends without offloads (the send buffer,
  offloads: the driver has carried an application's traffic on a real host, and nothing
  there asked for either), or on several cores (subchannels).

## Evidence

- The packet-device contract suite passes on three kinds of simulated host
  (`hyperv_netvsc_test`), which between them take each side of the table above.
- `hyperv_netvsc_fuzz` runs the parsers, and the whole driver, against a port that says
  anything at any time: every lease comes back once. Two minutes, 179,462 runs, no
  finding.
- The sources read, with their revisions, are in decision 0200's list.
