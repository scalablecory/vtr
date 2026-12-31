# 0292: A channel for each core on Hyper-V

- Status: proposed
- Date: 2026-12-31
- Phase: 16
- Governs: `hal/hyperv/`, `hal/hyperv-board/`, `libraries/net/net-config/`,
  `libraries/net/netstack/`

Nothing here is built or measured. **[D]** is in a document of Microsoft's, **[L]** only
seen in Linux 6.12's driver, **[O]** only seen in Microsoft's OpenVMM, which is not
Hyper-V.

## Context

The owner, 2026-12-31: "After the benchmark, next steps is vtr hyper-v multicore using all
cores evenly". With 4 processors core 0 is busy for 87 to 94 % while the machine uses 41
to 55 % (`plan/adhoc/phase-16-details.md`, "Core 0 of an image on several cores"). So each
other core is at 24 % (HTTP/1.1) to 43 % (HTTP/3), if both columns are of one moment. No
trace says what core 0 does with the difference.

**Where a frame goes today.** `NV` is `hal/hyperv/src/netvsc_data.cpp`, `CC` and `CR` are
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

So a frame of another core costs core 0 two copies in and one out, and all the driver's
work.

**How the host spreads frames.** A device has a first channel and, when asked for (NVSP
message 133), up to so many more, offered as channels of the same instance with numbers
from 1 **[L, O]**. Each is opened for a virtual processor of the guest's choice, whose
SynIC gets its interrupts **[L]**; the SynIC is each processor's own **[D]**.

- **Received:** the guest gives the switch a key of 40 bytes, the kinds of hash and a
  table by `OID_GEN_RECEIVE_SCALE_PARAMETERS`. The hash is Toeplitz's; its lowest bits
  choose the table's entry **[D, for network cards]**. That the switch takes this OID over
  RNDIS, and that an entry is a channel's number and not a processor's, is **[L, O]**.
- **TCP** is hashed by addresses and ports, a fragment by the addresses alone **[D]**.
- **UDP** has kinds of its own **[D]**. Linux does not ask for them, and OpenVMM does not
  offer them **[L, O]**. Without them UDP is hashed by the addresses **[D]**: then all
  HTTP/3 of one client address, so of the whole load tool, comes to one channel.
- **What is no IP** has no hash and goes to a default **[D]**, thought to be the first
  channel.
- **Sent:** the guest chooses the channel. The host sends a table of 16 entries as advice
  (message type `SEND_INDIRECTION_TABLE`). Linux follows it for its own flows, and uses
  the channel of arrival for what it forwards **[L]**.
- Control messages go over the first channel only **[O]**. A received packet is given back
  on the channel on which it came **[L]**.

**What could make this fail, or slower than today** (listed before the design):

1. HTTP/3 stays on one channel, for want of a hash of UDP's ports.
2. The host serves all channels on one of its processors: then our cores are even, and the
   way to the machine is as full as today, at some 95,000 packets a second.
3. The switch wants its own table followed for sending, and is slower or reorders without.
4. Less batching: a ring of a quarter of the traffic is empty more often, so there are
   more signals and interrupts for each packet. A core that sleeps has its own wake-ups.
5. The load tool is the next limit: it was at 60 to 89 % already.
6. A hash is not even: with 128 connections the fullest core has some 1.16 times the mean
   on 4 cores and 1.33 on 8; with 512 it is 1.08 and 1.17 (normal approximation). Today's
   has the same fault.
7. The receive buffer is one for all channels and the host divides it **[O]**: with eight,
   today's 1 MiB is some 64 frames for each, and a burst is lost.
8. A core that computes keeps its own channel full, where core 0 would have emptied it.
   Its clients wait as today; nobody else's do any more.

## Decision

**The shape**

- **1.** The adapter is divided. The *adapter* (start, stop, control messages, keepalive,
  address, link) stays with the bus on core 0. A *lane* is one channel with its rings, its
  slots for frames sent and received and its counts. It belongs to one core, which alone
  reads and writes it. Core 0 has the first channel's lane.
- **2.** Core k receives from its lane and sends on it. Its frames cost one copy in and
  none out, as core 0's do today; core 0 does nothing for them. The buffers are core k's,
  and come back to it on the same lane.
- **3.** The same function says where a flow goes, in the host and here: one key from
  entropy, and `core = cores_of[Toeplitz(flow) & mask]`. The table that the host gets has
  that core's channel in the same entry. In a machine with such a card it takes the place
  of `steer`'s SipHash.
- **4.** Correctness never rests on the host. A core that gets a frame of another passes
  it on as core 0 does today (`finds`), and counts it. For TCP that count is to stay
  near 0. A frame for a connection that the core knows needs no hash.
- **5.** A core sends on its own lane always, against the host's table if need be. So the
  order within a flow holds. Measurement 3 can change that.
- **6.** With fewer channels than cores, core k uses lane `k % channels` for what it
  receives, through the inbox, and sends through a ring to that lane's core. With one
  channel, or a host that refuses, that is today's way, by today's code.
- **7.** Pay for use: a machine of one core, and many cores with another card, link none
  of this. The driver becomes a template of its set of lanes, with `netvsc` as the name of
  the form for one; each form is an object file of its own. A pointer or an `if` in
  today's class is ruled out, for it would add a field. The check is +0 bytes on
  `kvm-x86_64-1core` and on `hello_web` for Hyper-V.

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
- **9.** HTTP/3 without a hash of ports: the core with the busy channel copies from the
  receive buffer straight into the owner's inbox, two copies and not three. Sending needs
  no help. The owner checks the frame in its own copy, since the host can change the
  original.

**The start**

- **10.** The adapter starts when the network says how many cores there are, and once each
  has its SynIC on and has told its processor's number. On one core it starts when it does
  today.
- **11.** Then: today's steps up to the link's state; ask for the capabilities (version 5
  or later, two queues at least); ask for channels; wait for their offers; share rings and
  open each, from core 0 and for core k's processor; core k attaches its lane; set the key
  and table, with UDP's kinds and, if refused, without; last the packet filter, as today.
- **12.** No frame comes before the filter, and the cable is "out" until then. So no
  channel opens while traffic flows, and nothing is lost, doubled or reordered by it.
  Channels are never added to a running adapter: another number of cores is another start.
- **13.** The receive buffer grows with the channels, 1 MiB for each, up to the 15 MiB
  that older hosts take.

**The end,** also when the adapter is taken away or fails:

- **14.** Core 0 sets the filter to nothing and asks each core to end its lane. The core
  refuses new frames, waits a second at most for "sent", gives back what it received,
  detaches and says so. Core 0 then closes the other channels first and the first one last
  **[L]**, and gets the memory back by the bus's rules (0201), each lane's by itself.
- **15.** A lane that ends alone, by a rescind or a broken ring, ends the adapter for all,
  and the next one starts. To go on with fewer would move flows, whose order would break.
- **16.** `ExitBootServices` and the reset need nothing new. The bus's first contact makes
  the host forget the firmware's channels, and the unload ends all of ours. But each core
  turns its SynIC off before its pages go to somebody else, as `other_core` does already;
  so a reset waits for the cores to rest.

| Who waits | For | At most | Afterwards |
|---|---|---|---|
| core 0, start | the cores' SynICs | until each has started | a core that failed ends the run, as today |
| core 0, start | capabilities, the answer on channels | 10 s, as each answer | refused: one channel. Silent: the start fails, and is tried again |
| core 0, start | the offers | 1 s | opens those that came; table and lanes are for these |
| core 0, start | an OPEN | 10 s | refused: that lane is left out. Silent: the start fails |
| core 0, start | key and table | 10 s | refused: closes the others, goes on with one |
| core 0, end | core k to end its lane | no limit; a line after 5 s | a core that computes has the rings, so nobody may have the memory. There is no network meanwhile |
| core k, end | "sent" for its frames | 1 s | the bus holds rings and frames until the host lets go |

**The seam for the flush levels** (`plan/adhoc/phase-16-details.md`, "Writes in the
largest packets")

- **17.** The lane is where frames of several connections meet, on one core and without a
  lock. It takes a frame with "more may come", and has one call that signals the host.
  `flush` calls it at once; else the core does at the end of its pass, or after a bounded
  number. Until that is there a lane signals as today. What crosses to another lane
  (item 6) carries the level with it.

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
  new at each start.
- **Deal connections to the core that has the fewest,** as on Linux and Windows. Here the
  hash says where the frames come, so each would be passed on for the connection's whole
  life.
- **Move table entries when a core is full.** In OpenVMM each change restarts the queues
  **[O]**, and connections would have to move. Left until a number asks for it.

## Steps

Each is merged alone. What exists: `testing/vmbus_host.hpp` and
`testing/netvsp_model.hpp`, a simulated host in one thread. It can offer a device with a
channel number, but says itself that it models no request for channels.
`net::testing::with_cores` runs a board's cores in turns by a seed, and
`hyperv_board_cores_test` runs programs on both together. QEMU has no NetVSC, so no boot
here tests any of it but the interrupts (`hyperv_vmbus_smp_demo`).

| Step | Test | On Hyper-V | Worth it when |
|---|---|---|---|
| 1. A probe image: capabilities, channels, table, frames for each channel | none, not kept | measurements 1 to 4 | two channels at least, and TCP to where our hash says: else stop here |
| 2. Toeplitz and the table in `netstack`; ports for what a core opens | Microsoft's published values; beside a plain bit-by-bit one; fuzz | | not above SipHash's time |
| 3. `netvsc` into adapter and lane, a move | today's tests, unchanged | | +0 bytes on one core |
| 4. The simulated host with N channels: refuses, gives fewer, late or never, ignores the table, no UDP kinds, takes one away | each as a case with its fault planted | | |
| 5. The driver with N lanes on that host | the packet contract on each lane; each row of the waits; random machines with "no memory back while the host may write" | | |
| 6. SynIC on each core, `core_card` with lanes, fewer channels than cores | `with_cores`, 2, 3, 4 and 8 cores and 1 to 8 channels: every frame once and in order; the adapter taken away; ThreadSanitizer on the hand-over | the ferry on 4 and 8 | the counts below |
| 7. Item 9, if measurement 2 says no | the same with UDP by addresses | HTTP/3's row | core with the channel at most 1.15 of the mean |
| 8. The signal once a pass, with the flush levels | signals counted in the model | exits for each packet | P50 of one connection not above today's |

**The number that decides** (step 6, at 2, 4 and 8 processors, for `cached-queries`, `me`
and `browse`, by all five ways, 512 connections): busy time of the fullest core over the
mean, at most 1.15 (2 and 4) and 1.25 (8), from 2.2 today on 4 by HTTP/1.1; and processor
time for a request, summed over the cores, not above today's. Not the requests a second
alone: the load tool or the way may be full first. On one core, nothing changes.

## What is not known

The lead runs these; 1 to 4 are the probe's, before any other step.

1. **How many channels does this switch give a vtr machine of 2, 4 and 8 processors?** The
   answer to the capabilities (queues, table size, kinds of hash) and to a request for 7.
   Known: a Linux machine with 2 processors on this host and switch got two queues.
2. **Does it hash UDP's ports?** Set the table with UDP's kinds and count frames for each
   channel, from one address with 64 ports. Again without them.
3. **Is another channel than the host's table names slower for sending?** The same frames,
   on the table's channel and on another: packets a second, Windows' processor time, and
   order.
4. **Does the host use a processor for each channel?** Windows' interrupt and deferred
   time of each processor with 1, 2 and 4 channels, at one rate that one channel can
   carry. And the packets a second at which each is full.
5. **What does core 0 do today?** Its cycles by part (read, copy, hash, wake, signal),
   once at 4 processors: how much the design can save.
6. **Are the load tool's ports spread evenly by the hash?** Connections for each core, at
   128 and 512. Ports in a row can come out more even than chance, or less, by the key.
7. **Does a frame come before the filter is set?** The probe counts them. Item 12 rests on
   it.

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

None yet. Read on 2026-12-31: Microsoft's "RSS Hashing Types", "RSS Hashing Functions",
"Introduction to Receive Side Scaling" and `NDIS_RECEIVE_SCALE_PARAMETERS`; Linux v6.12's
`drivers/net/hyperv`, `drivers/hv/channel_mgmt.c`, `drivers/hv/channel.c` and `vmbus.rst`;
OpenVMM's `netvsp/src/lib.rs`. No document of Microsoft's on the NVSP messages was found.
Not read: the text of [MS-RNDIS] on these two OIDs; the driver's matrix of it names
neither.
