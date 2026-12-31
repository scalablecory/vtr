# Phase 13g: details

The whole text of open items that are too long for
[the phase file](../phase-13g-virtual-machines.md).

## The start and the end of an adapter's lanes

For step 5 of decision 0292 (the driver with a channel for each core), written before its
code. A fresh reader found 16 faults in the first form by reading and 8 in the second
(N1 to N8); this is the third, and "What the reader changed" says where each went. The
driver is written from it (`netvsc_lanes.hpp`). R2, the notes on S0, on the size of the
receive buffer, on the key and on a core's own end are for step 6, which is not built.

**Who takes part.** *A*: the adapter's coroutine, on core 0, with the bus. *H*: the host.
*Lane k*: channel k, its rings, slots and counts; *core k* has it while it is attached.
Channel 0's lane is A's own and has no state word. Rings and the receive buffer go to the
host and come back through the bus, on core 0. The leases of frames in a lane's slots are
of core k's pool, which only core k may touch.

### Rules that the tables rest on

- **R1. A core destroys nothing while its lane is not "none".** Its network, pool, loop
  and interrupts stay, and it keeps turning its lane, after its program has ended too.
- **R2. The adapter ends with each `run_on_every_core`,** not with the board, when the
  cores have lanes. A core whose program and network are over says "over" and goes on
  turning. Such a core hands every frame to core 0, as is done today for a core that has
  left. It says "over" only when its lane has "sent" for each frame, or after
  `network_leaves_within`, so that a planned end finds no last frame under way. When all
  are over, core 0's own network leaves, then A ends all lanes, then each core goes. A
  program that fails ends all the others (as today), so "all over" comes for a failure
  too, and A needn't begin sooner. A core that failed before it had a loop counts as over.
  - An "over" core also empties the ring of the cores that send through it (fewer channels
    than cores), and keeps its pool and the news of the network for that until all are
    over (N5).
  - The order on core 0: all "over"; its own network leaves; A's end; it turns its loop
    until each core has destroyed its part and called `left`; `board.rest()` last, which
    turns no loop (N7).
  - The end of a run is a token of its own, given to every wait of `keep_going`: the one
    for an offer, the pause between two starts, S0. A's end is over at once when there is
    no adapter or `keep_going` has returned after "lost"; E10 comes before `stop()` throws
    that. It holds on every way out of `run_first_core`, a throw of `net.start()` too
    (N4).
- **R3. A never releases a frame of a further lane,** and gives none to the bus
  (`vmbus::hold`). The bus gets the rings and the lane's work memory alone; the leases
  stay in the lane's slots until core k releases them in state "returned".
- **R4. A change of a state rings the other core always,** without asking whether it
  sleeps: `board.ring(k)`, and `board.ring(0)` from core k. `crew::may_sleep` does not
  look at a lane, and a ring that comes before the sleep ends the next one.
- **R5. A's waits are looked at in every poll of core 0,** whatever moved, also when lane
  0 has failed (whose poll skips `served()` today). They look at each lane's state, its
  failure flag, `ended()` of its channel, and for a "detached" lane at whether the host
  still has its rings. A's wait while the adapter runs is one of them. So a dead channel
  is seen though its core computes or never attached (N1).
- **R6. Every end goes through E2 and E4,** also after a rescind, a failure, a stop, or
  when the bus was left. Only what is said to the host is left out then.

### A lane's state

One atomic word for each further lane. The two changes marked * can meet, so they are
compare-and-exchange; no others can.

| State | Written by | Meaning | Who may touch rings and slots |
|---|---|---|---|
| none | A, or core k from "returned" | no channel, or left out | nobody |
| open | A, for all lanes at once, when the last OPEN has its answer | the lane waits for its core | nobody |
| attached * | core k, from open | core k reads, completes, sends | core k |
| ending | A, from attached | no new frame goes out; core k drains, for 1 s at most | core k |
| detached | core k, from ending; or A *, from open | nobody looks any more | A; the frames nobody |
| returned | A, when the host is done with the lane's memory, or at once when no frame was under way | the frames may go | core k |

- Core k reads the lane's other fields only after its change to "attached" succeeded. So a
  lane that is "open" again in a later start, or that A took away, is never read by
  halves.
- A lane that never attached holds no frame: A writes "none" and not "returned".
- A failure (a corrupt ring, a refused signal) is a flag beside the state, set by core k.
  It changes no state: core k stops reading and sending, rings A, and waits for "ending".
  So a failure and an end that begin at once do not meet.
- After "detached" A alone looks at the rings, and no `end()` of the bus is under way on
  the channel: A and the bus are on one core, and neither waits in the middle of it. With
  R1 the core's interrupts still stand.

### The start

Each row is one wait of A's. "Alone" is a start as today's, with one channel.

| Wait, at most | Refused | Wrong answer | Never | Late, after the limit | The adapter rescinded | Channel k rescinded | Stop asked for |
|---|---|---|---|---|---|---|---|
| S0. Each core has reported its SynIC, or has left or failed, and its lane is "none" | a core that failed gets no lane, and the run ends as today | - | no limit: a core that computes is waited for; a line after 5 s | - | the start is given up | none there yet | ends at once |
| S1. Today's steps to the offloads, 10 s each | as today | as today | as today | as today | as today | none yet | as today |
| S2. What the switch can spread, 10 s | alone | alone, counted | start fails, the next is alone | the start is over; the bus had its channel closed | start fails | none yet | end from E1 |
| S3. The request for channels, 10 s | alone | more than asked: as many as asked. None: alone | start fails, the next is alone | as S2; if the host does not withdraw the offers, their serial is old | start fails | none yet | end |
| S4. The offers, 1 s for all | - | a number not asked for: never looked at. A number twice: the newest that is not rescinded | goes on with those that came; none: alone | stays unopened until the adapter ends | start fails | as one that never came | end |
| S5. Ring memory, no wait | no page: that lane is left out | - | - | - | - | - | - |
| S6. OPEN of channel k, 10 s | left out | as today (the bus) | start fails, the next is alone; its rings stay with the bus | the bus answers a late yes with a CLOSE | start fails | left out, whether its own OPEN had its answer or not: no lane is "open" yet | end |
| S7. Key and table, 10 s | with UDP's kinds: once more without them. Again: see below | as refused | start fails, the next is alone | as S2 | start fails | start fails | end |
| S8. The filter, 10 s | as today | as today | as today | as today | start fails | start fails | end |

- **S0 begins when the network has said how many cores it has;** a plain `net::machine`
  says one, and then there is no S0. Meanwhile `kept_adapter::stands()` is "settled", or
  the next run would leave the bus after 1 s. What the cores reported belongs to one run
  and is cleared at its end. The lanes' words lie in the adapter, as the crew goes before
  A does (N6).
- **S6 gives the lanes to the cores at its end,** all at once, after a look at each
  channel's `ended()`. Until then every lane is A's, and to leave one out is A's alone.
  From "open" on, a rescind is the end of the adapter (S7).
- **The receive buffer** is shared in S1, before the number of channels is known, so its
  size goes by the cores of S0, 1 MiB for each and 15 MiB at most, in one piece. Without
  memory for that: the size for one channel. Without memory for that: as today.
- **"The next is alone":** a host that never answers one of these questions serves today's
  driver well, and asked for ever it would never have a network. The adapter keeps the
  serial of channel 0's offer. That number outlives a CLOSE and is new when the host
  offers the adapter anew. It is one start of 10 s for each offer. Whether a move to
  another host brings a new offer is not known.
- **While the bus holds memory of a further lane** (its rings unanswered), each start is
  alone too, with new memory. So one set of lanes is the most that can be lost. A lane
  with a frame under way stays "detached" until the bus says that the host has let go of
  this lane's rings, by the number of their share and not by all that the bus holds (N3).
  A asks in every look of R5, so also while a later adapter runs. S0 does not wait for
  such a lane.
- **A table that is refused for good:** the channels stay open. The host then sends
  everything on channel 0, core 0 passes it on as today, and each core still sends on its
  own lane. Correctness never rests on the host, and a second way to close channels falls
  away. Its price: a lane that only sends can still end the adapter by failing.
- **One key for the crew's life,** made by `run_on_every_core` beside its other secrets. A
  later start has the same key, so a living connection stays with its core when the lanes
  are the same. Only the table changes. Its entries are atomic bytes that the cores read
  relaxed; an old entry costs one frame that is passed on.
- **A does not wait for core k to attach.** A core that computes attaches late, and its
  frames lie in the ring meanwhile. An interrupt before the attach is not lost
  (`vmbus_channel.hpp`).
- **Offers are told apart from an earlier start's** by the instance, the number, and a
  serial newer than the request.
- **Not all channels in a row:** numbers 1 and 3 without 2 are two lanes. The host's table
  holds the channel's number, ours the core's.
- **Core k sees "running" late.** A sets it before the filter is sent, and a frame that
  comes to a lane which has not seen it yet is kept in a slot, as today.

### The end

It begins when all cores are over (R2), by a stop, by a failure of any lane, by a rescind
of any channel, or by a host that is silent to a keepalive. Then always all lanes end.
"Silent" below: channel 0 ended, or is broken, or still owes an answer, or the bus was
left. A keepalive that was refused or not answered is no broken channel: `stop()` clears
that failure (`farewell`) and says what it can, as today (N8).

| Step | A waits for | At most | Never, or refused | A lane fails meanwhile | A channel is rescinded meanwhile | Silent |
|---|---|---|---|---|---|---|
| E1. The filter to nothing | the answer | 1 s | goes on | goes on | goes on | left out |
| E2. "ending" to each attached lane; "detached" where it is still "open" | no answer; it rings core k | - | - | - | - | done |
| E3. Channel 0's own drain, beside E4 | its ring empty, all completed, "sent" for all | 1 s | goes on | goes on | goes on | left out |
| E4. Each further lane "detached". Core k reads, completes and waits for "sent" for 1 s together, or not at all when its channel has ended or failed; then it detaches whatever is left | each core | none; a line after 5 s | see below | detaches at once | detaches at once | done |
| E5. HALT | the completion of its packet | 1 s | goes on | - | goes on | left out |
| E6. Revoke, only if no lane owes the host a part of the buffer | nothing | - | - | left out | left out | left out |
| E7. CLOSE of the further channels, begun together, and their memory | the bus | 11 s for all: 10, and the 1 that a rescind adds | the bus keeps that lane's memory; goes on | - | the bus has it | done |
| E8. CLOSE of channel 0 | the bus | 10 s | "lost" if the offer still stands, as today | - | as today | done |
| E9. The receive buffer | the bus | 10 s; none if E8 had no answer | as E8 | - | - | done |
| E10. "returned" to each lane whose memory is back or that has no frame under way, "none" to one that never attached | no answer here; S0, or the core's own end, waits for "none" | - | a lane with a frame whose memory the host still has stays "detached", and R5 looks again | - | - | done |

- **E4 has no limit of A's:** a core that computes has the rings, and nobody may have
  their memory while it does. The network is gone meanwhile, and a line says which core.
  Once the core turns, its 1 s is a true bound: a host that sends without end, or an out
  ring that stays full, ends with it.
- **One word, "ending",** so HALT comes after every lane is done. No frame that core k
  gave to its ring is overtaken by HALT unless the second ran out, and none is sent after
  it.
- **E6:** a lane says with "detached" whether it completed all that it read. A also looks
  whether the lane's ring is empty, since one that never attached has read nothing. A ring
  that the host broke counts as not empty.
- **E7 before E8 is an order of answers.** Where E7 gives up, and in the destructor, the
  order that is left is that of the messages: the driver has the bus post the further
  CLOSEs at once (`post_further_closes`) before it gives up channel 0. That is a call of
  the lanes' and no rule of the bus, so an image with one channel pays nothing for it. It
  can't help in two cases, where the host may take the whole adapter for closed first:
  - The host has no room for a message just then. The bus posts the CLOSEs later, in the
    order of its offers.
  - An OPEN was never answered. That channel has no CLOSE to post yet, and the bus sends
    one when a late yes comes.
- **A CLOSE that is due from an earlier connection** holds nobody up: the bus has
  forgotten that offer, posts nothing about it, and the call says that all is posted.
- **"Begun together":** A gives all the channels up (`vmbus::give_up`), which takes no
  task and no memory, and waits once until the bus holds none of them. One after another,
  7 silent lanes would take 70 s. It waits for the lanes of this start only: what the bus
  has held since an earlier one had its 11 s then.
- **The adapter destroyed right after a stop** does what is left of E10 itself, for the
  lanes that the host has let go of. The frames of the others stay the host's.
- **"Lost"** is only for the rings of channel 0 or the receive buffer, unanswered on an
  offer that still stands. `kept_adapter` then gives up for good, as today. A further
  lane's memory never leads there.
- **A core's own end waits for "none".** If A's end is over and a lane is still "detached"
  after 1 s, core 0 leaves the bus, which makes the host forget all, then writes
  "returned"; if even that fails it panics, as `let_go` does today for core 0's pool. This
  happens before the cores' networks go: `let_go` would come too late.
- **A stop that is canceled:** the states only go forward, and the next stop goes on from
  E2. `netvsc::stop` returns at once today for a "lost" adapter while the bus holds
  anything; that short way is allowed only after E4.
- **A second stop** while one runs is not allowed, as today: the adapter's one coroutine
  calls it. A task that waits to receive is told `closed` by its own core, in "ending".
- **The sum at worst:** 1 + 1 + 1 + 11 + 10 + 10 s with a silent host, and the time that a
  core computes. Today: 3 times 1 s and 2 times 10 s.

### What nobody can see

1. Whether HALT, or the filter at nothing, ends the sending on the further channels. A
   frame that comes after "detached" stays in a ring that nobody reads, goes with the
   CLOSE, and makes E6 leave the revoke out if it is there by then.
2. Whether the host still sends out what we give it once the filter is at nothing. R2 has
   the planned end wait before that; an end by a failure may lose such frames.
3. What Hyper-V does with a table when one of its channels is rescinded alone. The model
   loses the frames until a new table comes.
4. Whether Hyper-V, as OpenVMM (`vmbus_channel/src/channel.rs`, `handle_close`), withdraws
   the further offers when channel 0 closes. If not, the next start finds old offers,
   whose serial is older than its request, and goes on with one channel after 1 s.
5. How long a core of a real program computes without a turn of its loop.

### What the reader changed

| Finding | Now | Differs from the reader's proposal |
|---|---|---|
| F1 a core's part ends with its lane attached | R1, R2 | A begins when all are over, for a failure too, since that ends the others |
| F2 frames of another core's pool | R3, "returned", the core's own end | no |
| F3 a channel rescinded in S6 after its OPEN | S6 | no lane is "open" before the last OPEN is answered, so the cell needs no two cases |
| F4 a rescind skipped "ending" | R6 | no |
| F5 reading without end | E4: 1 s for all three | no |
| F6 a lost wake-up | R4 | no |
| F7 "lost" for a further lane | "Lost", E7, "While the bus holds memory" | no |
| F8 two words | one | no |
| F9 `end()` against the detach | R1, the notes on the states | no |
| F10 the revoke | E6 | A looks into the ring of a lane that never attached |
| F11 a dead channel seen late | R5 | no |
| F12 a canceled stop | "A stop that is canceled" | no |
| F13 no row before S1 | S0 | it also waits for "none" |
| F14 no memory for the buffer | "The receive buffer" | no |
| F15 a new key at each start | "One key" | no |
| F16 an offer twice | S4 | no |
| N1 A sleeps on a lane's word | R5 | no |
| N2 a leave of the bus for no frame | "returned", E10 | no |
| N3 one lane's memory comes late | "While the bus holds memory" | no |
| N4 to N7, for step 6 | R2 and S0 | no |
| N8 "failed" is a broken channel | "Silent" | no |

### The run of the cores

For step 6, written before its code. It says what `net::run_on_every_core` does when the
card has a queue for each core (`detail::spreading_card`), and nothing of it is compiled
for another card.

**Who has what.** The *crew* (`lanes_crew`) lives for one run: the rule, the ways, the
end. The *adapter* (`kept_lanes`) lives as long as the board, with the lanes' words. Its
lanes are made at the first run and stay (F4): when all cores of a run have gone, core 0
has the adapter forget who had joined (`cores_left`), and the next run's cores join anew.
A lane whose rings the host kept is so still known in the next run, which starts with one
channel.

**The way out of a core** is one number for each core, which core 0 writes when an adapter
has started, before it tells that the cable is in: the core on whose lane this one sends.

| The number is | The core sends | It receives |
|---|---|---|
| its own | on its lane, without a copy | from its lane, and from its inbox what others pass on |
| 0 | through the ring to core 0, as with one channel | from its inbox |
| another core's | through a ring to that core, made when first needed; without memory for it the number is 0 | from its inbox |

A stale number costs a frame, as a cable that is out does. A frame that comes to a lane
goes by the rule of the table: to its flow's core, by `finds`; and what is no flow (ARP,
echo, a group, a fragment) to core 0, which looks at it as at one of its own channel.

| Who waits | For | At most | Who wakes it | The second in line, or the end meanwhile |
|---|---|---|---|---|
| A, before S0 | a network that says how many cores it has | - | core 0's next poll | the leave of the bus ends the wait |
| A, S0 | each core's `join` or `stay_out` | none; a core that fails before its loop says `stay_out` | the core's ring | the end of the run ends it (N4) |
| core k | the way out: nothing. It sends, and the frame is lost or refused | - | - | - |
| core k, over | "all lanes are back", then its lane "none" | as A's end; it turns its loop, passes frames on and sends for the others (N5) | the crew's news, the lane's ring | - |
| core 0 | each other core over, or failed | none; a line after 5 s names one, as today | the crew's news | its own network stays, for the cores that send by it |
| core 0 | A's end | the end's table; a line after 5 s names the core that A waits for | A runs on core 0 | - |
| core 0 | each lane "none" or "returned" | 1 s; then the machine leaves the bus, and what is still held after that panics | the core's ring | - |
| core 0 | each core has left | none; each is about to | the crew's news | `board.rest()` after it turns no loop (N7) |

**The order at the end, on core 0:** its program is over; every other core is over; its
own network leaves; A's end; "all lanes are back"; every core has left; `rest()`; the card
goes, and the adapter forgets the crew. When `net.start()` or the constructor throws, no
other core has begun: the card's destructor asks for A's end itself, which finds nobody.

**What a program with one core on such a board has:** a `net::machine` says that it has
one core, and the adapter starts with one channel, by the same code.

**Ports.** A connection that core k opens takes a port for which the rule names k, so its
answers come to k's lane. The port is of the core's share too, so with n cores and one
peer there are about 16,384 / n² of them: 256 with 8 cores. After those, others are taken,
whose frames another core passes on.

**The receive buffer** has 1 MiB for each core, and without memory for that the size for
one channel, which the lanes then share. They work with a small
buffer too, and lose more when a core computes.

### Tests that follow

One for each cell that is no "-" or "as today", on the simulated host. Step 4 gets what it
lacks: a mute for each channel, RNDIS answers that come late or twice, and further offers
that are not withdrawn. Then random machines: 1 to 8 channels, a fault drawn for each row,
an end at any moment, a core that does not turn for 1, 5 and 50 s. Three questions at the
end: has memory gone back while the host could write to it; while its core still had the
lane; and was a frame released on another core than its pool's?

The simulated host turns one core at a time, so F2, F6 and F9 need real threads: a test of
step 6 with one thread for each core under ThreadSanitizer, in which lanes start, end and
start again while the cores send, sleep and leave.
