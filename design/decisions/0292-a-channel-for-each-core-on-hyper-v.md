# 0292: A channel for each core on Hyper-V

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-31; step 10
  is not built)
- Date: 2026-12-31
- Phase: 16
- Governs: `hal/hyperv/`, `hal/hyperv-board/`, `libraries/net/net-config/`,
  `libraries/net/netstack/`, `benchmarks/suite/count_runs.py`

**[D]** is in a document of Microsoft's, **[L]** only seen in Linux 6.12's driver, **[O]**
only seen in Microsoft's OpenVMM, which is not Hyper-V. **[M]** was measured on a real
Hyper-V on 2026-12-31, on one computer ("Evidence").

## Context

The owner, 2026-12-31: "After the benchmark, next steps is vtr hyper-v multicore using all
cores evenly". With 4 processors core 0 is busy for 87 to 94 % while the machine uses 41
to 55 % (`plan/adhoc/phase-16-details.md`, "Core 0 of an image on several cores"). So each
other core is at 24 % (HTTP/1.1) to 43 % (HTTP/3), if both columns are of one moment.

**What core 0 does with the difference is wake the others, not copy for them [M].** With 4
processors under load the interrupt that wakes another core took 23 to 47 % of core 0's
time, 42,000 to 67,000 cycles each (12 to 20 us), 14,000 to 36,000 times a second. All its
work on their frames together (two copies, the look-up, the hand-over) took 2 to 6 %. A
channel for each core ends the interrupts for received frames, as the host then wakes each
core itself; that is what this design saves.

A cheaper interrupt saves some of it on a card with one queue too. This host has no x2APIC
and recommends MSRs of its own in the place of the APIC's memory-mapped registers; with
them the interrupt took 27,000 and 29,000 cycles, against 49,000 and 44,000 without (the
middle of each run's loaded spans, two runs each by turns, on a PC in use), and 21 and
26 % of core 0's time, against 36 and 32 %. The requests answered did not rise: the one
channel is the limit there. Why one MSR write still costs so much is not known. It goes to
a core that has halted, which the host then has to start; that may be it.

**Where a frame goes today** (as of 79eacb323). `NV` is
`hal/hyperv/src/netvsc_data.cpp`, `CC` and `CR` are
`core_card.hpp` and `crew.hpp` in
`libraries/net/net-config/include/vtr/net_config/detail/`.

| Step | A frame of core 0 | A frame of core k |
|---|---|---|
| in: the host interrupts | core 0, the one channel's | the same |
| read the packet, note the frame | `serve` NV:282, `on_transfer` NV:356 | the same, core 0 |
| copy 1: receive buffer to a buffer of core 0 | `take` NV:519 | the same, core 0 |
| whose is it: SipHash, then a look into the stack | `leads` CC:153, `finds` CC:185 | the hash alone |
| copy 2: into core k's inbox, 256 frames | | `pass` CR:228, `put` CR:109, core 0 |
| wake core k, if it sleeps | | `wake` CR:588: an interrupt, an exit |
| copy 3: into a buffer of core k | | `take` CC:203, `fill` CC:225 |
| give the part of the receive buffer back | `complete_transfers` NV:551 | core 0 |
| out: copy 1 into the ring to core 0 | | `try_transmit` CC:106, `send` CR:253 |
| wake core 0, if it sleeps | | CR:588 |
| copy 2 into a buffer of core 0 | | `let_out` CC:335, `goes` CC:371 |
| into the channel's ring, no copy of the frame | `try_transmit` NV:84 | core 0 |
| signal the host, if it had read all: a hypercall | `vmbus_channel.cpp:53` | core 0 |
| "sent" comes back, the buffer is free | `on_completion` NV:322 | core 0 |

So a frame of another core costs core 0 two copies in and one out, all the driver's work,
and the wake-up, which costs several times as much as the copies together.

**How the host spreads frames.** A device has a first channel and, when asked for (NVSP
message 133), up to so many more, offered as channels of the same instance with numbers
from 1 **[L, O]**. Each is opened for a virtual processor of the guest's choice, whose
SynIC gets its interrupts **[L]**; the SynIC is each processor's own **[D]**.

- **Received:** the guest gives the switch a key of 40 bytes, the kinds of hash and a
  table by `OID_GEN_RECEIVE_SCALE_PARAMETERS`. The hash is Toeplitz's; its lowest bits
  choose the table's entry **[D, for network cards]**. The switch takes this OID over
  RNDIS, and an entry is a channel's number and not a processor's **[L, O, M]**. To set a
  table took it 8 to 15 ms **[M]**.
- **TCP** is hashed by addresses and ports, a fragment by the addresses alone **[D]**.
  Each of some 25 million TCP frames came to the channel that our own hash names **[M]**.
- **UDP** has kinds of its own **[D]**. Linux does not ask for them, and OpenVMM does not
  offer them **[L, O]**, and this host says that it has none. Yet it spread UDP by the
  ports, whether they were asked for or not **[M]**: one client address, 64 ports. A host
  that goes by the addresses **[D]** would bring all HTTP/3 of one client address, so of
  the whole load tool, to one channel.
- **What is no IP** has no hash and goes to a default **[D]**, thought to be the first
  channel.
- **Sent:** the guest chooses the channel. The host sends a table of 16 entries as advice
  (message type `SEND_INDIRECTION_TABLE`). Linux follows it for its own flows, and uses
  the channel of arrival for what it forwards **[L]**.
- Control messages go over the first channel only **[O]**. A received packet is given back
  on the channel on which it came **[L]**.

**What could make this fail, or slower than today** (listed before the design, and what
the measurements said of it):

1. HTTP/3 stays on one channel, for want of a hash of UDP's ports. Not on this host.
2. The host serves all channels on one of its processors: then our cores are even, and the
   way to the machine is as full as today. Not so: each channel had a processor of its
   own, and two channels carried 1.7 to 1.8 times what one did.
3. The switch wants its own table followed for sending, and is slower or reorders without.
   Neither in a way that decides anything ("Evidence").
4. Less batching: a ring of a quarter of the traffic is empty more often, so there are
   more signals and interrupts for each packet. A core that sleeps has its own wake-ups.
   This is so: at one rate Windows' deferred work rose from 67 to 73 % of a processor with
   one channel to 91 to 101 % with two and 122 % with four.
5. The load tool is the next limit: it was at 60 to 89 % already. With 4 channels no
   processor of Windows' was over 71 %, so that is likely where that number ends.
6. A hash is not even: with 128 connections the fullest core has some 1.16 times the mean
   on 4 cores and 1.33 on 8; with 512 it is 1.08 and 1.17 (normal approximation). Seen
   with 128 on 4: 1.06 and 1.09. Today's has the same fault.
7. The receive buffer is one for all channels and the host divides it **[O]**: with eight,
   today's 1 MiB is some 64 frames for each, and a burst is lost.
8. A core that computes keeps its own channel full, where core 0 would have emptied it.
   Its clients wait as today; nobody else's do any more.

## Decision

**The shape**

- **1.** The adapter is divided. The *adapter* (start, stop, control messages, keepalive,
  address, link) stays with the bus on core 0. A *lane* is one channel with its rings, its
  slots for frames sent and received and its counts. It belongs to one core, which alone
  reads and writes it. Core 0 has the first channel's lane. There is one channel for each
  core and never more, though the host gave 8 to a machine of 2: with 8 on 4 cores it
  spent more of its own time and answered no more.
- **2.** Core k receives from its lane and sends on it. Its frames cost one copy in and
  none out, as core 0's do today; core 0 does nothing for them. The buffers are core k's,
  and come back to it on the same lane.
- **3.** The same function says where a flow goes, in the host and here: one key from
  entropy, and `core = cores_of[Toeplitz(flow) & mask]`. The table that the host gets has
  that core's channel in the same entry. In a machine with such a card it takes the place
  of `steer`'s SipHash. The key is drawn so that the ports of a client's connections,
  which follow each other, meet every entry alike (`receive_spread::draw_key`). A key
  drawn blindly need not: of 4,000, 13.7 % gave the fullest of 8 cores more than 1.25
  times the mean of 64 connections, and 6.9 % the fullest of 4. In each key drawn here six
  bits for each address family are fixed. By them the port's lowest three bits choose
  among 8 cores by themselves, whether a client takes every port or every second one, and
  whichever it begins with.
- **4.** Correctness never rests on the host. A core that gets a frame of another passes
  it on as core 0 does today (`finds`), and counts it. For TCP that count is to stay
  near 0. A frame for a connection that the core knows needs no hash.
- **5.** A core sends on its own lane always, against the host's table if need be. So the
  order within a flow holds. Measurement 3 found no reason to follow the table.
- **6.** With fewer channels than cores, core k uses lane `k % channels` for what it
  receives, through the inbox, and sends through a ring to that lane's core. With one
  channel, or a host that refuses, that is today's way, by today's code. As built, a core
  without a lane sends through the ring to core 0, however many channels there are: its
  frames then cost core 0 a copy and a place, and core 0 does more than the others. The
  host that was measured gave every core its channel, so the ring to another lane's core
  is not written.
- **7.** Pay for use: a machine of one core, and many cores with another card, link none
  of this. The driver becomes a template of its set of lanes, with `netvsc` as the name of
  the form for one; each form is an object file of its own. A pointer or an `if` in
  today's class is ruled out, for it would add a field. The check is +0 bytes on
  `kvm-x86_64-1core` and on `hello_web` for Hyper-V. As built, `netvsc_lanes` is a class
  on top of `netvsc`, and the start and the end are one body for both, a template. The
  order of the closes (item 14) is a call of `netvsc_lanes`' and no rule of the bus, which
  would have cost each image with the bus some 200 bytes.

**Which frames go where**

| Frame | Comes to | Has it |
|---|---|---|
| TCP to a service | the owner's channel | that core. It stays there for the connection's life |
| TCP that a core opened (PostgreSQL) | the owner's | the opener: it picks a port whose hash is its own, by some `cores` tries |
| UDP to a port that each core has (HTTP/3) | by ports, the owner's; else by addresses | the owner by ports. In the second case one core passes on |
| QUIC whose client changes its port | as a new flow | another core, usually: the client connects again (0289 item 38, unchanged) |
| UDP to a port that one core has (DNS) | any | the port's core, by the machine's table of UDP ports |
| a fragment | the addresses' | passed to core 0, which does what it does today |
| ARP, DHCP, groups, other broadcasts, ICMP | the first channel, or any | passed to core 0, likewise |

- **8.** Fragments, ARP and the rest go to core 0 even when they come to core k. So the
  memory of parts, the check of the address and the lease stay in one place.
- **9.** On a host that spreads UDP by the addresses alone, item 4 passes HTTP/3's frames
  on, correctly and with today's cost, and `passed` counts them. This host spreads by the
  ports, so nothing faster is built. Were such a host to matter: the core with the busy
  channel copies from the receive buffer straight into the owner's inbox, two copies and
  not three, and the owner checks the frame in its own copy.

**The start**

- **10.** The adapter starts when the network says how many cores there are, and once each
  has its SynIC on and has told its processor's number, or has failed. On one core it
  starts when it does today. Every wait of the start and the end against every failure is
  in `plan/adhoc/phase-13g-details.md`.
- **11.** Then: today's steps up to the link's state; ask for the capabilities (version 5
  or later, two queues at least); ask for channels; wait for their offers; share rings and
  open each, from core 0 and for core k's processor; give the lanes to the cores, all at
  once; set the key and table, with UDP's kinds and, if refused, without; last the packet
  filter, as today. The key is one for the life of the cores' network: a connection that
  outlives an adapter stays with its core.
- **12.** No frame comes before the filter, and the cable is "out" until then. So no
  channel opens while traffic flows, and nothing is lost, doubled or reordered by it.
  Channels are never added to a running adapter: another number of cores is another start.
- **13.** The receive buffer grows with the cores, 1 MiB for each, up to the 15 MiB that
  older hosts take. It is shared before the channels are known. Without memory for it the
  adapter starts with the size for one channel, and with one channel.

**The end,** also when the adapter is taken away or fails:

- **14.** Core 0 sets the filter to nothing and asks each core to end its lane. The core
  refuses new frames, has one second for reading, giving back and "sent" together,
  detaches and says so. Only then does core 0 tell the host to halt. It closes the other
  channels first and the first one last **[L]**, and gets the memory back by the bus's
  rules (0201), each lane's by itself. The core releases its own frames, as its pool is
  its own. The lanes end with each `run_on_every_core`, and no core destroys anything
  before its lane has ended.
- **15.** A lane that ends alone, by a rescind or a broken ring, ends the adapter for all,
  and the next one starts. To go on with fewer would move flows, whose order would break.
- **16.** `ExitBootServices` and the reset need nothing new. The bus's first contact makes
  the host forget the firmware's channels, and the unload ends all of ours. But each core
  turns its SynIC off before its pages go to somebody else, as `other_core` does already;
  so a reset waits for the cores to rest.

| Who waits | For | At most | Afterwards |
|---|---|---|---|
| core 0, start | the cores' SynICs, and their old lanes | until each has reported or failed; a line after 5 s | a core that failed ends the run, as today |
| core 0, start | capabilities, the answer on channels | 10 s, as each answer | refused: one channel. Silent: the start fails, and the next ones ask for one channel, as long as the host makes the same offer |
| core 0, start | the offers | 1 s | opens those that came; table and lanes are for these |
| core 0, start | an OPEN | 10 s | refused: that lane is left out. Silent: as above |
| core 0, start | key and table | 10 s | refused: the channels stay, for sending; core 0 passes on what it receives. Silent: as above |
| core 0, end | core k to end its lane | no limit; a line after 5 s | a core that computes has the rings, so nobody may have the memory. There is no network meanwhile |
| core k, end | its ring to be empty, "sent" for its frames | 1 s for all | detaches; the bus holds the rings, and the lane its frames, until the host lets go |
| core 0, end | the closes of the further channels | 11 s for all | the bus keeps what is not back, and the next starts ask for one channel until it is. The first channel's or the receive buffer: no network any more, as today |
| core 0, end | memory for the adapter's stop | 5 tries, a second apart | the lanes end without it, and the first channel is left to the bus |
| core k, its own end | its lane's memory | 1 s after the adapter's end | core 0 leaves the bus, so that the host forgets all; if that fails, a panic |

**The seam for the flush levels** (`plan/adhoc/phase-16-details.md`, "Writes in the
largest packets")

- **17.** The lane is where frames of several connections meet, on one core and without a
  lock. It takes a frame with "more may come", and has one call that signals the host.
  `flush` calls it at once; else the core does at the end of its pass, or after a bounded
  number. Until that is there a lane signals as today. What crosses to another lane
  (item 6) carries the level with it. Not built, and not planned: the count that was to
  come first says that it saves little (step 8, "What stops the machine").

## Alternatives

- **Only move the copying off core 0:** hand over buffers and not copies. It leaves core 0
  all interrupts, packets, signals and completions, on one channel that is full at 95,000
  packets, and needs buffers that go back to another core's pool. The better step only
  where the host has one channel.
- **Fewer connections for core 0,** or none. Right at one load and wrong at each other,
  for the share depends on the frames for each answer. The one channel stays the limit,
  and with 2 processors "none" is half the machine.
- **One channel on which all cores send, under a lock.** Core 0 would still receive
  everything, and the hot path would get an atomic.
- **Keep SipHash as the owner's rule.** The host cannot compute it, so three of four
  frames on 4 cores would come to the wrong core. Toeplitz is weaker: who finds two ports
  that meet can make more of them. That costs balance, never correctness, and the key is
  new for each `run_on_every_core`.
- **Deal connections to the core that has the fewest,** as on Linux and Windows. Here the
  hash says where the frames come, so each would be passed on for the connection's whole
  life.
- **Move table entries when a core is full.** In OpenVMM each change restarts the queues
  **[O]**, and connections would have to move. Left until a number asks for it.
- **An end that does not wait for a core that computes.** Core 0 closes the channel all
  the same and parks the old lanes with all their memory until that core has looked; the
  next start has lanes and memory of its own. It is safe, for one parked generation. It
  costs two sets of lanes in the driver and, for 8 cores, some 14 MiB that are parked. It
  helps only a core that computes for seconds at the moment when the adapter goes away,
  and long computations are to give way anyway. So the end waits, and says for whom: the
  board prints a line once it has waited 5 s for the same core.

## Steps

**How far it is** (2026-12-31). Built, and run on the real host: steps 1 to 6 and step 9.
Decided not to be built: step 7, since the host spreads UDP itself, and step 8, since few
signals are left to join. Still proposed: step 10, which waits for a reason, as at most
0.43 us of a request are left for it. Open in step 6: the number that decides with 512
connections, `me` and `browse`, and the way out for a core without a channel (item 6).

Each is merged alone. What exists: `testing/vmbus_host.hpp` and
`testing/netvsp_model.hpp`, a simulated host in one thread, which since step 4 gives an
adapter several channels and has the faults of that step.
`net::testing::with_cores` runs a board's cores in turns by a seed, and
`hyperv_board_cores_test` runs programs on both together. QEMU has no NetVSC, so no boot
here tests any of it but the interrupts (`hyperv_vmbus_smp_demo`).

| Step | Test | On Hyper-V | Worth it when |
|---|---|---|---|
| 1. A probe image: capabilities, channels, table, frames for each channel | none, not kept | measurements 1 to 4, 7: done | two channels at least, and TCP to where our hash says: both so |
| 2. Toeplitz and the table in `netstack` | Microsoft's published values; beside a plain bit-by-bit one; fuzz | | not above SipHash's time |
| 3. `netvsc` into adapter and lane, a move | today's tests, unchanged | | +0 bytes on one core |
| 4. The simulated host with N channels: refuses, gives fewer, late or never, ignores the table, no UDP kinds, takes one away | each as a case with its fault planted | | |
| 5. The driver with N lanes on that host | the packet contract on a further lane; each row of the waits; random machines with "no memory back while the host may write" | | |
| 6. SynIC on each core, `core_card` with lanes, fewer channels than cores; ports for what a core opens, which have their first user here | `with_cores`, 2, 3, 4 and 8 cores and 1 to 8 channels, no more than cores: every frame once and in order; the adapter taken away; ThreadSanitizer on the hand-over | the ferry on 4 and 8 | the counts below |
| 7. A faster way for item 9 | | | falls away: the host spreads UDP by its ports |
| 8. Not built: the signal once a pass, with the flush levels | | hypercalls for each frame: done | falls away: there is little to join ("Evidence", "What stops the machine") |
| 9. Built and kept: a lane's ring lets the host interrupt again only before its core sleeps, and not each time that the ring is empty | interrupts counted in the model, for a core awake, asleep and falling asleep; planted: no second look after it | intercepts from outside for a frame | they fall by what is above the sleeps, and P50 of one connection is not above today's: both so ("Evidence", "Step 9 on the same host") |
| 10. Proposed, not built, as step 9 leaves little of it: the end of an interrupt without an intercept (EOI assist) | an interrupt that ends with the bit set, without it, and one inside another | register writes for a frame | they fall towards 0 |

**The number that decides** (step 6, at 2, 4 and 8 processors, for `cached-queries`, `me`
and `browse`, by all five ways, 512 connections): busy time of the fullest core over the
mean, at most 1.15 (2 and 4) and 1.25 (8), from 2.2 today on 4 by HTTP/1.1; and processor
time for a request, summed over the cores, not above today's. Not the requests a second
alone: the load tool or the way may be full first. On one core, nothing changes.

How evenly the cores compute is judged by `json` (2026-12-31), since its answer shares
nothing between them: `cached-queries` has all its rows behind one lock (decision 0291),
and `me` and `browse` ask databases that are the same for all. Those three stay for the
time of a request. `json` is so cheap that the load tool is likely to be full before 8
processors are at 50 %, so there 25 % judges.

## What is not known

Seven questions were asked before the first step; "Evidence" has the answers. Open:

- **Another host.** All of it is one computer, one build of Windows and its internal
  switch. A physical network card behind the switch can spread UDP otherwise, or give
  fewer channels. The driver asks and counts, and assumes neither.
- **IPv6.** The host names it among its kinds of hash; no frame of it was sent.
- **512 connections:** how even the hash is. Seen: 128, once at each rate, one key.
- **Why an interrupt to a halted core costs 27,000 cycles** where a core still wakes
  another: for the frames of item 8, and a card with one queue.

## Consequences

- Memory: some 460 pages for one channel today, and about as much for each further one.
- The balance is that of a hash. A core whose clients ask for more is busier, as 0289
  says.
- 0202 item 1 ("one core, one reader") becomes "one reader for each channel"; 0289 items
  31 and 32 stay for cards with one queue.
- **Other cards.** `core_card` asks a card for two things: a lane for this core, and, if
  it has one, the rule by which it spreads frames. Without a rule SipHash stays, and
  frames are passed on. So KVM's virtio-net would fit, whose driver here has queue pairs
  with a core each already (`examples/multiqueue-http`), and Intel's cards that take a key
  and a table. Neither is designed here; whether each can be given a rule is from memory,
  and to be read first.

## Evidence

**Measured on 2026-12-31** by a probe image on a real Hyper-V (Windows build 26300, a
Ryzen 9 5950X), which answers HTTP/1.1 without a stack, and by cycle counters in the
shop's image. Neither is kept. The load came from the same computer, one run of 9 s
each.

1. *Channels.* The host names 64 queues, a table of 128 entries, and hashes of TCP over
   IPv4 and IPv6, none of UDP. Of 7 further channels asked for it gave 7, to 2 processors
   and to 4, all open 30 ms after the start.
2. *UDP's ports.* From one address and 64 ports the datagrams came to all 8 channels, by
   the hash of addresses and ports, with UDP's kinds asked for and without.
3. *Sending against the host's table,* 8 channels on 4 processors, by turns, requests a
   second. One frame for an answer: 157,435 and 157,196, by the table 162,335 and 161,485.
   Two frames: 163,642 and 164,850, by the table 152,474 and 153,923. Acknowledgments that
   repeated the last one: 152 and 13 against 7 and 2, of some 2.8 million frames; in the
   first run 60 requests came again.
4. *Windows' processors.*

   | Channels | At 40,000 requests a second: Windows' deferred work, of one processor | The most: requests a second |
   |---|---|---|
   | 1 | 73 % (2 processors), 67 % (4) | 102,508 and 101,847; one Windows processor full |
   | 2 | 91 %, 101 % | 182,300 and 170,408; two nearly full |
   | 4 | 122 % (4) | 178,214; none over 71 % |
   | 8 | not run | 157,196 to 162,335 |

5. *Core 0 of today's image,* 4 processors, 58 spans of two seconds under load: "Context"
   has the parts. A signal to the host by hypercall took 4,600 to 12,000 cycles.
6. *Evenness,* 128 connections on 4 channels: the fullest had 1.06 and 1.09 of the mean.
7. *Before the filter* came 13 packets, none of them a frame. Before the first table, all
   came to the first channel. The first table took 8 ms; each later one 15 ms, for the
   probe then turned the hash off before it, a request of its own. For each request the
   host sent a table for sending: all 0 for "off", its new one for "on".

The adapter's end with 8 channels took 60 ms, and the machine started again after it.

**Step 6 on the same host** (2026-12-31, commit ccbb6c9e9, the shop's image; one run, not
a quiet computer: others were building). The host gave 4 channels to 4 processors, each
its own. No answer was wrong in any of the five ways, and the machine ended without a
panic. The fullest core's channel had 1.01 of the mean number of frames on 4 processors,
1.05 on 2. Busy time, the fullest core over the machine's share: HTTP/1.1 1.05, h2c 1.07,
HTTP/3 1.09, HTTP/2 1.14. Requests a second at a share of the 4 processors, where one
channel had been full at 104,000 to 127,000:

| Way | 25 % | 50 % | 75 % |
|---|---|---|---|
| HTTP/1.1 | 72,421 | 146,227 | the load tool is full |
| HTTPS | 58,147 | 121,850 | 183,819 asked, not held while measured |
| h2c | 71,138 | the load tool is full | |
| HTTP/2 | 56,238 | 101,288 | the load tool is full |
| HTTP/3 | 40,667 | 94,421 | the load tool is full |

So the load tool's processors were the limit there.

**One quiet run on the same host** (2026-12-31, commit 83056fe3b, `cached-queries` of 35
rows, 128 connections, each figure measured once, for a second or a few; the 2 processors
with `browse` and 32 connections, no share asked). 2, 4 and 8 processors had a channel
each, and the fullest channel 1.02, 1.04 and 1.03 of the mean number of frames. The
machine ended cleanly each time. In one run 8 datagrams to groups came on further
channels, so the host spreads those too; in the 8 processors' run none.

Busy time of the fullest core over the mean, which is to be at most 1.15 on 4 and 1.25 on
8, and processor time for a request, of all cores together, in microseconds:

| Way | 4: at 25, 50, 75 % | 8: at 25, 50, 75 % | 4: time | 8: time |
|---|---|---|---|---|
| HTTP/1.1 | 1.09, 1.09, 1.08 | 1.20, 1.17, not reached | 14.7, 14.2, 13.9 | 16.1, 17.2 |
| HTTPS | 1.06, 1.14, 1.11 | 1.09, 1.11, 1.10 | 18.8, 17.6, 17.4 | 19.3, 21.4, 22.8 |
| h2c | 1.06, 1.10, 1.04 | 1.07, 1.08, 1.13 | 16.2, 15.8, 15.4 | 17.8, 19.6, 19.4 |
| HTTP/2 | 1.10, 1.08, 1.10 | 1.15, 1.18, 1.14 | 19.1, 19.0, 19.2 | 20.7, 22.2, 23.2 |
| HTTP/3 | **1.22**, 1.08, 1.12 | **1.46**, **1.28**, **1.26** | 22.4, 22.0, 23.0 | 23.9, 25.7, 27.6 |

Requests a second at 75 %, on 4 and on 8: HTTPS 173,422 and 264,605, h2c 191,273 and
291,177, HTTP/2 164,260 and 248,820, HTTP/3 140,052 and 207,229. HTTP/1.1 had 213,916 on
4; on 8 the load tool was full at 305,237, with the machine at 68.5 %.

This is not yet the number that "Steps" asks for: that has 512 connections, and `me` and
`browse` too. HTTP/3 is over the goal, and a request costs more on 8 processors than on 4.
Neither is explained. For HTTP/3 chance is suspected: the load tool asks Windows for
random UDP ports, and 128 of them on 8 cores give a fullest core of 1.37 of the mean on
average, and of 1.19 to 1.62 in 9 of 10 draws (computed). On 4 cores it is 1.18, and 1.06
to 1.34. With 1,024 connections on 8 cores the range is 1.06 to 1.21, so a run with them
can tell.

**A second quiet run** (2026-12-31, commit b8bd74e00, the same host; each figure once, for
a second).

*HTTP/3 with 1,024 connections on 8 processors:* the fullest core has 1.22, 1.17 and 1.18
of the mean at 25, 50 and 75 %, within the goal of 1.25. So what was over it with 128 goes
with the number of connections, as chance would have it. Whether chance is all of it is
not shown: at 50 and 75 % the cores with an odd number had 55 of 100 parts of the work,
where independent draws of 1,024 give 50, give or take 1.6 (by hand, taking time for
connections).

*The lock is not the cause of the dearer request.* On a quiet Linux the look-ups of a
request take 0.38 to 0.40 us with one set for all on 4 cores and 0.43 to 0.47 on 8 (0291).
And at 25 % by HTTPS a request became dearer by as much without the rows: from 4 to 8
processors 18.1 to 20.0 us with 35 rows, 11.9 to 13.8 with 1, and 9.8 to 11.5 with `json`,
which shares nothing. By h2c it was 16.4 to 18.5, 10.9 to 11.3 and 9.6 to 10.1. With 35
rows it was 17.9 to 22.0 and 18.0 to 24.1 by HTTPS at 50 and 75 %, and 16.3 to 19.2 and
17.0 to 20.5 by h2c. With 1 row and with `json` the load tool was full before 8 processors
were at 50 %. The cause is open.

*Nor is the computer's clock.* In two rounds by HTTPS with 35 rows it ran at 4.39 GHz
beside a machine of 4 processors and at 4.37 beside one of 8. A request took 79, 78 and 79
thousand cycles on 4 (second round: 80, 79 and 82) and 83, 91 and 93 on 8 (86, 91 and 99),
at 25, 50 and 75 %: 1.06, 1.15 and 1.20 times as many. Left are memory and the third
cache, which each half of this processor has for itself; two of the machine's processors
on one core of the computer; the signals to the host; and what our cores share. What
splits these is a count for each request, on 4 and on 8: passes and sleeps of the loop,
interrupts and frames, which the machine tells the load tool (`server_did`), and the
hypercalls, which the hypervisor counts. A count that grows names the work. If none does,
the same work takes longer. Then only a line of memory that all our cores write is still
ours, and the rest is the computer's.

*TCP can be uneven too.* By h2c with 35 rows the fullest of 8 cores had 1.47 of the mean
at 50 % and 1.34 at 75 %, over the goal; in the run before 1.08 and 1.13. The work was
divided by halves: cores 0 to 3 had 63 of 100 parts at 50 %, and cores 4 to 7 had 63 at 75
%. That is what a Toeplitz hash can do with ports in a row. It is linear, so each bit of
the core's number is a parity of some bits of the port. When only high bits of the port
are in that parity, 128 ports in a row can lie mostly on one side, by the key of that
start and the first port. The key of that day did not keep it away: it was even for 128
ports from a multiple of 128 on, and a client begins anywhere. Computed over 20,000 keys
and first ports, 128 connections on 8 cores: the fullest had more than 1.25 of the mean in
5.6 % of them, at least 1.47 in 4.0 %, and 2.00 at worst. With the six bits of item 3,
over 40,000: 1.06 at worst, 1.19 when one port in 20 is taken by others, and 1.03 on 4
cores. That this was the cause of the 1.47 is suspected: it is seldom, and nobody noted
the ports or the connections of each core in that run.

**A quiet run with the repaired key** (2026-12-31, commit 8dd3778b0, the same host, 35
rows, 128 connections whose ports were in a row; each figure once, for a second). At 75 %
of 8 processors the load tool was full.

| | 4 processors at 25, 50, 75 % | 8 processors at 25, 50 % |
|---|---|---|
| The fullest core, by connections: HTTPS | 1.02, 1.02, 1.02 | 1.07, 1.02 |
| h2c | 1.02, 1.05, 1.05 | 1.07, 1.07 |
| The same by time: HTTPS | 1.12, 1.13, 1.07 | 1.18, 1.12 |
| h2c | 1.06, 1.09, 1.04 | 1.09, 1.09 |
| us a request: HTTPS | 18.2, 17.5, 17.4 | 19.0, 20.3 |
| h2c | 16.1, 15.7, 15.1 | 17.8, 18.6 |

So TCP is even. No frame went from one core to another.

*The dearer request is no more work of ours.* At 50 % a request on 8 processors had 0.90
times the passes of one on 4, 0.86 to 0.88 of the sleeps, 0.91 to 0.92 of the interrupts
and as many frames, and took 1.16 (HTTPS) and 1.18 times (h2c) as long. At 25 % the counts
are within 5 % and the time is 1.04 and 1.11 times. What stops the machine does not grow
either (below). So the same work takes longer. With answers of 500 rows, on a computer in
use, the counts were 0.78 to 1.21 times as many and the time 1.06 to 1.39 times.

*Nor does it take Hyper-V.* The shop as a program of Windows, without a machine, held on
some of the computer's 16 cores (2026-12-31, `json`, 128 connections, three rounds to and
fro of 3 s each; the median). Each half of the processor has a third cache of its own. The
load tool had 3 cores of each half, or 6 of the second half alone where the row says
"far". Microseconds a request, at 12,500 and at 25,000 requests a second for each
processor:

| The shop's processors | HTTPS | h2c | Times the row it is held against |
|---|---|---|---|
| 4 cores in the first half | 22.00, 22.53 | 21.36, 22.05 | |
| 4 cores in the second half | 25.17, 24.20 | 24.50, 23.61 | 1.07 to 1.15 of the first |
| 2 cores in each half | 25.72, 25.68 | 25.02, 24.92 | 1.13 to 1.17 of the first |
| 4 cores in each half | 28.90, 29.96 | 28.18, 29.51 | 1.31 to 1.34 of the first |
| 2 cores of the first half, both threads of each | 28.88, 29.99 | 28.06, 29.47 | 1.31 to 1.34 of the first |
| 4 cores in the first half, far | 26.41, 26.11 | 25.74, 25.26 | 1.15 to 1.20 of the first |
| 8 cores in the first half, far | 29.88, 30.34 | 29.26, 29.70 | 1.13 to 1.18 of the row above |

So Hyper-V is not needed for it: from 4 to 8 processors a request becomes dearer by a
third here, and by 16 to 18 % there. The way between the halves costs some 9 to 10 %: 2
cores in each half against the mean of 4 in the one and 4 in the other. (Against the first
half alone it is 13 to 17 %, but the second half is dearer by itself.) Twice the cores,
with twice the requests, in one half cost another 13 to 18 %. On Hyper-V a virtual
processor has no fixed core, so its 4 are likely to have such ways already, and none of
these factors can be taken over as a number.

What it can't tell: whether it is memory at all, or how much of it is Windows' own
network, whose work for the shop counts as the shop's; why the second half is dearer; and
the clock, which these runs did not take alone. At 25,000 with 8 processors the load tool
was busy in every run, so those four figures are the weakest.

*Which words do several cores write for a request?* By reading, for `json` over TCP, once
the connection is open; nothing was counted.

| Word | Who writes and who reads | When |
|---|---|---|
| A number that all cores write | none was found in our code | |
| `server_of_all::running_`, the requests at once | all cores, twice a request | only with `web::limits::requests`, which the shop does not set |
| A port's `open_` and `server_of_all::connections_` | all cores | only when a connection opens or closes, the latter with a limit |
| The page heap's lists and lock | the core that takes or gives back pages | when a pool grows or shrinks; an arena keeps its last page |
| `crew`'s counts of frames passed on, and its rings | the sender and the other core | a frame for another core: none in these runs |
| A further lane's `state_`, `broken_` and its channel's `ended_` | written at the start and the end; core 0 reads all three of every lane in each pass | they lie beside `stats_` and `unsignaled_`, which the lane's core writes for its frames and signals. So core 0 takes these lines from each other core in each pass |

The last row is the one place that grows with the cores, and it is in the image alone: the
program of Windows has no lanes, and becomes dearer all the same. So it can't be the whole
of it, and what it costs is not measured.

**What stops the machine** (2026-12-31, the same commit and calls, on a computer in use:
the counts are to be used, the times less so). The hypervisor counts for each virtual
processor what it had to do for it, and what one took. Its counter's unit is a nanosecond:
number times cost gives the time that it says it was busy. For one frame sent, which is
one request here, on 4 processors by HTTPS:

| | busy for 10-25 % | 40-55 % | 55-70 % | ns for one |
|---|---|---|---|---|
| `hlt`, a core that sleeps | 0.73 | 0.29 | 0.09 | 3,508 to 4,126 |
| Register writes, all but 0.01 of them ends of interrupts | 1.05 | 0.70 | 0.37 | 590 to 622 |
| Signals to the host, a hypercall | 0.78 | 0.47 | 0.19 | 1,465 to 1,717 |
| Interrupts from outside while the machine runs | 0.38 | 0.51 | 0.40 | 1,170 to 1,403 |
| All: no CPUID, no port, no page fault | 2.95 | 1.96 | 1.04 | 1,412 to 1,615 |

By h2c the signals are 0.53, 0.30 and 0.17. On 8 processors by HTTPS all are 2.90 at 10-25
%, 2.00 at 25-40 and 1.27 at 40-55, of the same four kinds.

- *Signals told together (step 8) would save next to nothing.* At a quiet load each answer
  is a pass of its own, with 1.7 to 2.3 passes for a request. At a busy one the host is
  awake and has not read the frame before, so nobody signals. Nor does an answer of many
  frames open the step again: with 500 rows it is 12 frames by HTTPS, and they take 2.1
  signals at 10-25 %, 1.5 at 40-55 and 0.8 at 70-85, on 4 processors. One for each answer
  would save 1.8 us of a request's 138. What would open it: a burst whose frames each
  signal. An answer of 200 KiB was not tried.
- *The timer is written for one small answer in a hundred.* It is in direct mode where the
  host offers that, and is armed only for a deadline that is nearer. An answer of 12
  frames has one register write that is no end of an interrupt, and at 10-25 % half an
  interrupt that is not the bus's. That this is the timer is suspected, and for which
  deadline is not known.
- *Some interrupts come to a core that is awake:* those above its sleeps, 0.31 for a
  request at 25 %, 0.40 at 50 % and 0.34 at 75 %, by the machine's own count. The reader
  of a ring lets the host interrupt again each time that it finds the ring empty
  (`ring_reader::refill`), also when its core goes on and will look again. Each ends with
  a register write, and is suspected to be one of the interrupts from outside, by which
  the hypervisor stops a processor that runs. Of those 0.08, 0.11 and 0.12 are left over
  on 4 processors in the three columns above, and 0.13 to 0.22 on 8: the host's own.

| What could go | us a request at 25, 50 and 75 % | Where Hyper-V allows it |
|---|---|---|
| Interrupts to a core that is awake (step 9, built since) | 0.55, 0.74 and 0.70 at most | the ring's own mask; no document of Microsoft's on the rings was found |
| The end of the interrupts that are left (step 10) | 0.43, 0.18 and 0.05 | TLFS, "Virtual Interrupt Controller", "EOI Assist": no intercept when no lower interrupt waits |
| The same by auto-EOI | the same, not both | "Inter-Partition Communication", "SINTx Registers"; "Implementation Recommendations", bit 9, may advise against it |
| The timer | 0.01 | "Timers", "Direct Synthetic Timers": in use |
| Signals (step 8) | little | |
| Sleeps | 2.5, 1.2 and 0.3 | none: `HV_X64_MSR_GUEST_IDLE` is an intercept too, and a core that looks on for a while burns a processor |

These are the machine's counts times the hypervisor's cost, on 4 processors by HTTPS,
beside 19.2, 18.5 and 17.7 us that a request took in that run. What an intercept costs the
machine's caches is not in them. The machine counts the end of the interrupt that wakes a
core as sleep, so most of step 10's saving shows in Hyper-V's count of the processor and
not in ours.

*A sleep also moves the processor.* Hyper-V put a virtual processor on another one of the
computer 1.43 times for a request at 10-25 %, 0.59 at 40-55 % and 0.18 at 55-70 %, on 4;
1.42 at 10-25 % and 0.24 at 40-55 % on 8. So a core that is as busy moves no more often on
8. Each move leaves the first and second cache behind, and the third when it is to the
other half. Where it moved to is not counted, so this can still be a part of the dearer
request.

**Step 9 on the same host** (2026-12-31, a quiet computer, `cached-queries` of 35 rows,
128 connections). Before is commit 66259befa, after is 8ee1f9c8e. One run of each, the new
one first, so each figure was taken once. For one request:

| | Interrupts before, after | Sleeps before, after | Processor time before, after, in us | |
|---|---|---|---|---|
| HTTPS, 4 processors, 25 % | 1.026, 0.748 | 0.728, 0.745 | 18.72, 17.49 | -7 % |
| 50 % | 0.694, 0.270 | 0.306, 0.270 | 17.44, 16.42 | -6 % |
| 75 % | 0.391, 0.083 | 0.075, 0.083 | 17.86, 16.22 | -9 % |
| HTTPS, 8 processors, 25 % | 1.049, 0.766 | 0.781, 0.762 | 19.89, 18.72 | -6 % |
| 50 % | 0.620, 0.228 | 0.241, 0.228 | 19.87, 18.75 | -6 % |
| h2c, 4 processors, 25 % | 1.010, 0.709 | 0.717, 0.708 | 16.83, 15.28 | -9 % |
| 50 % | 0.597, 0.244 | 0.265, 0.245 | 15.73, 14.72 | -6 % |
| 75 % | 0.389, 0.077 | 0.103, 0.077 | 15.32, 14.56 | -5 % |
| h2c, 8 processors, 25 % | 0.991, 0.692 | 0.726, 0.690 | 17.57, 16.88 | -4 % |
| 50 % | 0.528, 0.223 | 0.220, 0.224 | 18.06, 17.20 | -5 % |

At 75 % of 8 processors no run has a number: none got there. The machine of 8 had 8
channels, one for each core.

- *The interrupts are now as many as the sleeps,* within 0.004 for a request in every row:
  no core is interrupted for the network while it is awake.
- *The hypervisor says the same.* On 4 processors by HTTPS, busy for 40-55 %, interrupts
  from outside fell from 0.488 to 0.146 for a frame, register writes from 0.506 to 0.263,
  and all intercepts from 1.433 to 1.036. Signals to the host were 0.301 and then 0.383.
  The seconds of such a class are not equally busy before and after, so that rise may be
  one of load alone.
- *It saves more than was reckoned, and why is not known.* On 4 processors by HTTPS it is
  1.23, 1.02 and 1.64 us at 25, 50 and 75 %, where at most 0.55, 0.74 and 0.70 were
  expected from the intercepts alone. What an intercept costs the caches was not in that,
  nor the work of our own handler. How much the difference of two single runs moves by
  itself was not measured here either.
- *One connection waits no longer that could be shown.* P50 of `plaintext` with 1,000
  requests a second, 6 starts of each in turns: by HTTP/3 426 us (418 to 434) before and
  432 (426 to 444) after, where a difference of 4.8 % would probably have shown. By HTTPS
  it is below 392 and below 396 us, mostly the load tool's own delay, so it says little.
- *A request on 8 processors is as much dearer as before:* 14 % at 50 % by HTTPS, before
  and after.

**Bytes of images** (`footprint.py diff` against ba95f63fc215, 2026-12-31, `.text`):
`hello_web_hyperv` and `hello_web` on `kvm-x86_64`, `hello_web` on `kvm-x86_64-1core`:
+0. `clipboard_uefi`, whose board has one channel: +0, and 52 bytes of names. `ferry_uefi`,
several cores with another card: -64 on `kvm-x86_64`, +0 on `qemu-aarch64`. With a channel
for each core `ferry_hyperv_uefi` has 58,816 more, and `shop_hyperv` some 60,000.

**Read** on 2026-12-31: Microsoft's "RSS Hashing Types", "RSS Hashing Functions",
"Introduction to Receive Side Scaling" and `NDIS_RECEIVE_SCALE_PARAMETERS`; Linux v6.12's
`drivers/net/hyperv`, `drivers/hv/channel_mgmt.c`, `drivers/hv/channel.c`, `vmbus.rst`
and, for step 9, `hv_begin_read` and `hv_end_read` in `include/linux/hyperv.h`, which mask
a ring while it is read and look again after; OpenVMM's `netvsp/src/lib.rs`. No document
of Microsoft's on the NVSP messages was found. Not read: the text of [MS-RNDIS] on these
two OIDs; the driver's matrix of it names neither.
