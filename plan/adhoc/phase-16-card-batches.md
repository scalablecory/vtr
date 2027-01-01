# The card's batch: 0293's step 6, for TCP and UDP

A design, with the counts it rests on (2027-01-01). Step 2 is built; steps 1, 3 and 4 are
not. The decision is [0293](../../design/decisions/0293-more-write-and-flush.md), items
12, 14, 15 and 19; UDP's part is step 3 of [QUIC's
batches](phase-16-quic-batches.md#3-the-card-told-once-a-turn).

**In short.** The card is told of each frame, where once for a pass of the loop would do.
What that costs depends on who is told. QEMU's virtio and Hyper-V tell us by a flag when
they needn't hear, so there little is left to save. The Intel cards and the GEM have no
such flag: each frame is a register write, and in a virtual machine an exit. In QEMU 16
answers of three frames took 48 writes, and 1.1 with a trial of this step. So it is worth
building, for those cards, and it is small. UDP needs no code of its own for it. Worth as
much is the third part, asking for room before a packet is made: today UDP says "sent" for
datagrams that the card refused. One frame for a whole turn's bytes (TSO) saves nothing
until a shipped image uses TSO, and none does.

## What is there today

**How it was counted.** A scratch program, not kept: two of `net::testing::sim_network`'s
hosts with a connection's ring of 16 KiB, as `net::machine` has. What the server sends
goes through the real driver and its register or ring model, and then to the client. Plain
TCP and UDP without TLS, GCC, counts only. The clock and the devices are simulated, so
each row is one run. Each device was tried in two ways: **quick**, it takes a frame as
soon as it is told; **slow**, it looks again only when the pass is over. A real one lies
between them. Then the same in QEMU 11.1.4 with KVM, by QEMU's trace of the register
writes and a capture of the frames.

**Frames,** the same for every card without TSO:

| Written | Frames | Passes of the loop that send |
|---|---|---|
| one answer of 200 bytes | 1 | 1 |
| 16 answers in one turn, or to 16 requests that come together | 16 | 1 |
| 256 answers of one moment | 256 | 4, for a pass resumes 64 |
| 4,000 bytes in one write | 3 | 1 |
| 20 writes of 500 in one turn | 7 | 1 |
| 64 KiB | 49 | 6 |
| 1 MiB | 769 | 66 |
| 16 UDP datagrams of 1,200 in one turn | 16 | 1 |

**How often the card is told:**

| Written | e1000e, GEM | virtio, NetVSC: quick | virtio, NetVSC: slow | Once a pass |
|---|---|---|---|---|
| one answer | 1 | 1 | 1 | 1 |
| 16 answers, or 16 datagrams | 16 | 16 | 1 | 1 |
| 256 answers | 256 | 256 | 4 | 4 |
| 4,000 bytes | 3 | 3 | 1 | 1 |
| 20 writes of 500 | 7 | 7 | 1 | 1 |
| 64 KiB | 49 | 49 | 6 | 6 |
| 1 MiB | 769 | 769 | 66 | 66 |

The last column was first worked out from the passes. Then a trial (below) gave the same
number in every row on virtio and the e1000e.

**With TSO** (virtio alone has it):

| Written | Frames today | One frame for a turn, tried | Segments on the cable |
|---|---|---|---|
| 4,000 bytes | 2 | 1 | 3 |
| 20 writes of 500 | 7 | 1 | 7 |
| 64 KiB | 14 | 12 | 49 |
| 1 MiB | 194 | 132 | 769 |

Only the bulk services of the test images call `stack::use_segmentation`. Every shipped
image sends by the tables above.

**Who decides, and the interrupts for frames that were sent:**

| Card | Who decides whether it is told | Interrupts for sent frames | TSO |
|---|---|---|---|
| virtio-net | the device: after each frame the driver makes a full fence and reads the device's event index or flag | none: the send queue has no vector, and buffers come back at the next poll or send | yes |
| NetVSC, one channel or a lane | the host: a signal only if it reads the ring and had read all before this packet | at most one for a pass: the host may interrupt only while the core sleeps | no, not in our driver |
| e1000, e1000e, igb | nobody: a fence and a register write for each frame | none | no, not in our driver |
| GEM | nobody: the same | none | no |
| vmxnet3 | there is no driver in the tree, so nothing to count | | |

The NetVSC model showed one interrupt for each pass that sent, in every row.

**Lanes.** Four cores that send 8 frames each, on the model with four channels (its rings
held 8): 32 signals with a quick host, 4 with a slow one. Each lane is a NetVSC of its
own. Over other cards the other cores give their frames to core 0, which sends up to 64 of
them in a go. Ringing core 0 costs something only when it sleeps (`crew`'s `wake`), so
that hand-over is a batch already; the card hears of each frame, as above.

**In QEMU,** the web app's test image on one core. A round is one request on each
connection, all at once; 50 rounds with one connection, else 20.

| | virtio today | with the trial | e1000e today | with the trial |
|---|---|---|---|---|
| told for an answer of 1 frame, alone | 1.00 | 1.00 | 1.00 | 1.00 |
| told for an answer of 3 frames, alone | 1.02 | 1.00 | 3.00 | 1.00 |
| told for a round of 16 answers of 1 frame | 1.15 | 1.10 | 16.00 | 1.10 |
| told for a round of 16 answers of 3 frames | 1.30 | 1.15 | 48.00 | 1.10 |
| a stream (chargen), 16 MiB read: frames, told | 12,792, 212 | 12,719, 199 | 12,303, 12,303 | 12,312, 1,028 |

QEMU's virtio is the slow device. A busy one is told less than once for a pass, which no
step of ours improves. The differences in virtio's columns are no more than chance may
give: one run each. Interrupts were traced too, but received and sent frames can't be told
apart there.

**On real Hyper-V** 0292 has counted ("What stops the machine"): 0.78 signals for a frame
on a quiet machine and 0.19 on a busy one; an answer of 12 frames takes 2.1, 1.5 or 0.8.
So that host is nearer to the slow one. A stream was not counted there. So the lead ran
`tools/hyperv/hv_signals.py` once (main at 8995bef52, 2027-01-01, on a computer in use):

| | Frames a second | Signals a second | Signals for a frame |
|---|---|---|---|
| an answer of one frame | 4,836 | | 1.000 |
| an answer of three frames | 15,133 | 10,088 | 0.667 |
| a stream (chargen) | 147,278 | 13,492 | 0.090 |

The border was set before the run: near 0.1 or below for the stream there is nothing to
gain. An answer of three frames would save one signal of two, which this page puts at 1 to
2 of some 200 microseconds. So the lead decided: NetVSC stays without the call, and the
part of step 4 for lanes is dropped.

**A frame that is refused.** One UDP socket, 600 datagrams in one turn, each card with its
usual ring: 256 places on virtio, 255 on the e1000e and the GEM.

| Device | Refused by the card | `send_to` said "sent" |
|---|---|---|
| quick, all cards | 0 | 600 |
| slow: virtio | 344 | 600 |
| slow: e1000e, GEM | 345 | 600 |

NetVSC refused none here, because the fixture had 700 places. TCP hears of a refusal,
takes the segment back and tries again after a millisecond. UDP throws the answer away
(`stack_udp.cpp`, `send_as`; `stack_udp6.cpp` alike).

## What was asked for, and where it is so

| The owner's wish | So today | Not so |
|---|---|---|
| "coalescing to maximally sized packets" | the short writes of a turn share a segment | with TSO: seven frames where one would do |
| "making use of any batching when we write" | virtio and NetVSC, when the host is behind | the Intel cards and the GEM, never |
| TCP writes to the driver "with batches and 'more'", and the driver does "exactly what is optimal for it" | no: `try_transmit` has no level | |
| `write` "allows it to go to the next layer. That is all" | TCP hands over, and can't say that more comes | |
| `flush` "can't lie" | yes: the card has been told before the write returns | a batch must keep this: step 1's table |

## What I would build

**The trial.** To have numbers and not guesses I changed the stack, the e1000 and the
virtio driver in some 40 lines, counted, and took it all out again. It had steps 1 and 3
without what makes them safe (the flush, the ring that is nearly full on the e1000e). The
seven tests of `netstack` and `web-server` that I ran on GCC passed with it, 304 cases;
they don't know a card that batches, so they say only that nothing else broke.

| Step | Saves | Image (kvm-x86_64) |
|---|---|---|
| 1. The card told once a pass, TCP and UDP | e1000e, GEM: 16 answers from 16 to 1, 1 MiB from 769 to 66. virtio: a full fence for each frame, and the same where the device is quick. QEMU's virtio, and Hyper-V by 0292: next to nothing | the trial: 400 to 420 bytes of its 544 (e1000e) and 560 (virtio). I expect some 600 with the flush and the full ring |
| 2. Room is asked for first | of 600 datagrams 344 that are thrown away and called "sent"; the rings between cores small again | 200 to 400, guessed |
| 3. One frame for a turn's bytes | 4,000 bytes: 2 to 1; 20 short writes: 7 to 1; 1 MiB: 194 to 132. In shipped images nothing, until one uses TSO | the trial: 136, which the e1000e image paid too, without any use |
| 4. Several cores | what step 1 saves, for core 0. Lanes: dropped, by the counts on Hyper-V above | 50 to 100, guessed |

Steps 1 and 2 first. Step 3 goes together with the decision to ship TSO (12k's item 4a),
and not before. Bytes are measured again at each first build.

### 1. The card told once a pass

- **The driver** gets an optional concept: `try_transmit(frame, level)`, where `io::more`
  says that the card needn't be told yet, and one `noexcept` call that tells.
  `try_transmit(frame)` stays and tells, as now: the guides, the demos and the drivers'
  tests call it, and with the trial, where it didn't tell, their frames would have stayed
  in the ring.
- **The stack** passes `more` for every frame, counts the untold ones, and tells at the
  end of its `poll()`. It makes no difference whether TCP, UDP, ARP or ICMP made the
  frame. So UDP needs nothing of its own, and QUIC's driver doesn't have to know which
  datagram is its last.
- **A driver without the concept** gets today's calls.

| While frames are queued and the card isn't told | What happens |
|---|---|
| the stack's `poll()` ends | told |
| 64 frames wait | told, and the count begins again |
| a write with `flush`, or an awaited flush (TCP, QUIC) | told before the call says "sent". It costs one call for each flush, as now |
| the ring is full | told, then the frame is refused: otherwise the card would never empty it |
| a frame is refused for another reason (no mapping) | the earlier ones stay counted, and go at the end |
| a frame is sent outside `poll()` (a task that the loop resumed) | `next_deadline()` says "now", so the loop can't sleep, and the next `poll()` tells |
| a handler computes for long behind a `write` | its frame waits for it. So does a `write`'s tail today; full segments don't. `flush` is for that, and the guide says so |
| the card is reset or stopped | its frames are given back as now; the call does nothing on a stopped card |
| the stack is destroyed with untold frames | as a full ring at that moment: they may not go. The owner of a machine ends its loop first, and its last `poll()` told |
| the cable is out, or has just come back | `machine::send` drops the frame before the card has it; it isn't counted |
| the program panics | the panic's text doesn't go by this card |

**64, and not fewer?** In all rows but one a pass had fewer frames, so the number changed
nothing. It bounds how long a card that is idle waits for its first frame: 63 more are
made meanwhile. 16 would tell 16 times for 256 answers and not 4. I'd begin with 64, as
0293 says, and try 16 in the same measurement.

**A lone small answer pays nothing: how to prove it.**

1. Counts, as tests: one frame, told once, in the pass that made it, with the clock where
   it was. They hold on the trial (the model and QEMU, both 1.00). A mutant that tells one
   pass later must fail them.
2. Instructions (`tools/perf/insn.py`, old against new). The trial, with a card that
   doesn't batch: a poll 50.7 and not 46.7, a UDP datagram of 64 bytes 945.7 and not
   911.7, an acknowledgment that comes in the same 1,481.7. That is not nothing: some 40
   instructions, beside an exit of a microsecond or more. The 34 of a datagram are to be
   made fewer.
3. Time: P50 and P99 of one connection at 1,000 requests a second, old and new in turns,
   in the lead's quiet window. 12k's rule stands: refused if the median grows by more than
   2 %.

**Tests.** `web_server_units_test`'s card learns to batch, and its column "told" reaches
its goal: 16 answers over HTTP/1.1 from 4 to 1, 32 at once from 7 to 1. One case for each
row above, each with a mutant; the contract of the packet device asks every card that has
the call.

### 2. Room is asked for before the packet is made

The stack says how many frames the card still takes; a driver that can't say counts as
having room, as today. On other cores of a machine it is the free places in the ring to
core 0, which the sender knows without asking anybody. QUIC's driver asks before
`connection::send`, which notes a datagram as sent when it makes it. A UDP send that finds
no room, or is refused all the same, says `no_buffer_space` and no longer "sent".

| While there is no room | What happens |
|---|---|
| QUIC has datagrams to make | none is made, nothing is noted as sent, its connection keeps its turn. The driver looks again after 1 ms, doubling to 16, as it does today for a missing buffer. Datagrams of its own that are on their way change nothing: their ends bring a buffer back, and say nothing of the card |
| places come back | neither virtio nor the Intel cards interrupt for a sent frame, so nobody is woken: a received frame or that timer brings the next look. NetVSC wakes the core |
| a program's own UDP socket sends | `no_buffer_space` at once, never a wait: a full card is a full queue and not memory running out (0295, item 4) |
| another protocol took the last place between the question and the send | the frame is refused, and now the sender hears it. For QUIC the datagram is then lost, as today |
| a datagram of several fragments | room for all of them, or none is made |
| TCP | as today: refused, taken back, tried again. It may ask first too, which saves making the segment |
| an awaited flush | waits until the packets are made and the card told; it ends with the connection, as today |
| a next hop isn't known, and all places to wait for its address are taken | its oldest frame gives way, or one of the hop that has the most, for both IP versions: a hop that never answers leaves room for a living one |
| so many hops are asked for that this one can't be | UDP hears `host_unreachable`, which QUIC takes for a lost datagram: `no_buffer_space` would hold up every other client. A TCP segment counts as lost and its timer sends it again |
| a card is broken, and never takes a frame again | UDP is told "sent", as over a cable that is out. TCP takes its segments back, but counts its probes as lost, and its connections end by their own timers |
| a card stays full for more than a minute | the hardware addresses are forgotten and can't be asked for, so TCP's segments count as lost then, and its connections end some minutes later |
| DNS or NTP asks a server | DNS asks again within the same attempt, reads on meanwhile, and doesn't blame the server. NTP's server goes on to the next question without a pause |
| the server stops | the stop is bounded by its limit, and no flush says "sent". The farewell to a client does not ask: on a full card it is refused, and that client waits for its own timer |
| the cable is out | room: the frame is dropped there, as now |
| core 0 never empties the ring | other cores never have room. Their clients time out; today they lose the same frames and call them sent |

2,000 clients lose nothing over HTTP/3 with 256 places for each core. With 256 for all,
which this page asked for, they lose 105 to 138, by the row "another protocol took the
last place", where the other is another core. The counts are in [the
details](phase-16-details.md#a-datagram-that-the-card-refuses). Who finds `send_to` in its
loop now hears a "no" that it never heard: DHCP, DNS, mDNS and NTP are read for it first.

### 3. One frame for a turn's bytes, where the card cuts them

A `write` doesn't send its full segments at once if the card segments. The connection
stands in the list of this turn, as one with a tail does today, and the end of the turn
makes one output of all. That gives both of step 6's goals in one place: 4,000 bytes and
the many short writes.

| While full segments wait for the turn's end | What happens |
|---|---|
| as many bytes as the largest frame holds are there | they go at once |
| the writer waits for room in its ring | the turn ends; what goes then makes no room until it is acknowledged, as now |
| a `flush` or an end | all goes at once |
| a `more` | the full segments at the turn's end, the tail stays, as now |
| the next hop isn't known, or the pool has no large frame | single segments, at the turn's end |
| the window is shut, or has room for a part | that part goes, in whole segments; the rest as now |
| something has to go again | goes as now; nothing waits for it |
| a handler computes for long behind a write | full segments wait for it, and today they don't. This is the price, up to the 16 KiB of the ring |
| the connection is reset or its slot has a new owner | it leaves the list, as a tail does |

A card without TSO keeps today's way: its segments are frames of their own anyhow, and
step 1 joins them. The 136 bytes must then be gone from such an image, or the report says
why not.

### 4. Several cores

Core 0 tells when it has let out the others' frames of a go, and for its own at the end of
its `poll()`: two calls at most. A lane is a NetVSC, which has no such call. No level
travels through the ring to core 0: what lies there is let out in core 0's next pass
anyway. A flush from another core is 0293's step 10.

| While another core's frames are on their way | What happens |
|---|---|
| core 0 sleeps | rung, as now, for the first frame only |
| core 0 lets out 64 and more wait | told, then the next go |
| the card is full in the middle of a go | told; the rest stays in the ring, looked at again after 1 ms |
| core 0 computes for long | the others' frames wait, as now. A lane is free of that |

## Not worth building

- **A batch for Hyper-V's sake.** By 0292's counts the host is told rarely when it
  matters, and one signal for an answer of 12 frames would save 1.8 of 138 microseconds. A
  stream takes 0.09 signals for a frame (above). So NetVSC has no such call, on one
  channel or on lanes.
- **Interrupts for sent frames** on virtio or the Intel cards. None come today. They would
  give places back sooner, which matters for core 0 asleep behind a full card, an item of
  its own ("A sent frame wakes core 0").
- **A timer that waits for more frames.** Each lone answer would pay, and 0293 refuses it.
- **A batch across passes.** 1 MiB takes 66 passes because 16 KiB fit in the connection's
  ring. A larger ring makes larger batches, but it is memory for each connection.
- **A driver for vmxnet3, or TSO in the Intel, GEM and NetVSC drivers, for this step.**
  Each is an item of its own. NetVSC's TSO was measured in 13g and recommended against.
- **A level for ARP, ICMP or acknowledgments.** They go at the pass's end with the rest.

## What is not known

| Question | What would show it |
|---|---|
| What a register write less is worth on the e1000e, in requests a second | the suite's `plaintext` and a large answer, in QEMU, before and after step 1 |
| Whether any cloud's virtio is a quick device, which would gain as the e1000e does | `notifications` beside `tx_frames` in the image's counters there |
| Whether 16 is better than 64 for a lone large answer: the card begins sooner | its time to the first byte, both ways |
| Why 1 MiB still makes two TSO frames for a pass | the sizes of the frames in the same program |
| What step 2 costs QUIC's driver for each datagram | `insn.py` at its first build |
