# 0202: NetVSC: Hyper-V's network adapter as a packet device, and how far RNDIS is followed

- Status: proposed (three deviations from [MS-RNDIS] wait for the owner, below)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/hyperv/`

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
  4f98616b855c). No send buffer is offered; OpenVMM accepts that, and whether Hyper-V's
  switch does is to be seen.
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
  behind them be served. Frames beyond the slots are dropped, completed and counted.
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
  are dropped unreleased, and the device cannot be used again.

### Where hosts differ

The simulated host of the tests can do each of these both ways.

| What | Hyper-V, as the guests report it | OpenVMM |
|---|---|---|
| Answer to an unknown version | status 2 | status 0 |
| The length of a received range | the message's, more or less | the whole part of the buffer |
| Where a frame starts in its message | any offset | 256 |
| An RNDIS header over two ranges | dropped with status 2 | accepted |
| Transaction ids of received packets | any | the first part's number, 0 included |
| An indication's buffer | outside MessageLength on some older switches (Linux 3946688edbc5) | inside |
| A QUERY without input whose offset is 0 | refused (FreeBSD) | accepted |

### [MS-RNDIS]: what is followed

`research/protocols/compliance/ms-rndis.md` has every requirement. Two input rules are
relaxed for named peers, as `plan/rules.md` allows:

- a frame may start at an offset that is not a multiple of 4 (2.2.14): Hyper-V sends such
  frames, by FreeBSD's account;
- DeviceFlags in an INITIALIZE reply is not checked (2.2.9): OpenVMM sends 1, NDIS's
  "connectionless", where the document has 0x10.

**Not accepted: three deviations put to the owner on 2026-12-22, not yet answered.** Until
they are, the plan item stays open.

- **a. A QUERY without input has InformationBufferOffset 20, not 0** (2.2.4). Linux and
  FreeBSD send 20, and FreeBSD notes that Hyper-V refuses 0.
- **b. RESET is never sent** (3.1.5, 3.1.6). After a violation, or an answer that does not
  come, the device fails, and `stop()` says HALT and closes the channel. Opening it again
  starts afresh. A violation in one received message is counted, and only that message is
  dropped.
- **c. There is no KeepAliveTimer** (3.1.2): the driver sends no KEEPALIVE of its own. It
  answers the host's. A keepalive would be one more request in the device's own message
  slot, sent from `poll()` after a time without traffic.

## Consequences

- An image pays for the driver only if it names it. It shares `vtr_hyperv` with the bus,
  whose users link none of it.
- A frame sent costs the host a mapping of the guest's pages. If a real host shows that
  this matters, a send buffer is added to item 2, and the measurement decides from what
  size.
- One copy per received frame is paid for safety.
- The memory of the receive buffer is the composition's to size: about 2 KiB for each
  frame that can be waiting.
- The driver and the simulated host come from one reading of the sources, so a shared
  mistake would pass every test. Only a real host can show it. The first suspects are the
  checks no guest makes: the RNDIS channel of a received message, and the reserved fields.
- Revisit when the driver runs on a real host (the send buffer, offloads), or on several
  cores (subchannels).

## Evidence

- The packet-device contract suite passes on three kinds of simulated host
  (`hyperv_netvsc_test`), which between them take each side of the table above.
- `hyperv_netvsc_fuzz` runs the parsers, and the whole driver, against a port that says
  anything at any time: every lease comes back once. Two minutes, 228,388 runs, no
  finding.
- The sources read, with their revisions, are in decision 0200's list.
