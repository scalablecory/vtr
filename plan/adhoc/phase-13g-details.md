# Phase 13g: details

The whole text of open items that are too long for
[the phase file](../phase-13g-virtual-machines.md).

## The start and the end of an adapter's lanes

For step 5 of decision 0292 (the driver with a channel for each core), written before its
code, for a fresh reader. Where it departs from the decision's table "Who waits" it says
so, and the decision follows once the reader has answered. Nothing here is built.

**Who takes part.** *A*: the adapter's coroutine, on core 0, with the bus. *H*: the host.
*Lane k*: channel k, its rings, slots and counts; *core k* has it while it is attached.
Channel 0 is A's own lane. All the memory of all lanes goes to the host, and comes back,
through the bus on core 0.

### A lane's state

One atomic word for each lane beside channel 0. Whoever writes it is named, and only the
two changes marked * can meet, so they are compare-and-exchange.

| State | Written by | Meaning | Who may touch rings and slots |
|---|---|---|---|
| none | A | no channel, or left out | nobody |
| open | A, after OPEN was answered | the host may write | nobody |
| attached * | core k, from open | core k reads, completes, sends | core k |
| ending * | A, from attached | no new frame goes out; core k reads and completes | core k |
| last | A, after HALT | core k reads until its ring is empty | core k |
| detached | core k, from last; or A *, from open | nobody looks any more | A |
| none | A, once the bus gave the memory back | | nobody |

A failure on lane k (a corrupt ring, a refused signal, a rescind) is a flag beside the
state, set once by core k, or by the bus through `ended()`. It changes no state: core k
stops reading and sending, wakes A, and waits for "ending" as any other lane. So a failure
and an end that begin at the same moment do not meet.

### The start

Each row is one wait of A's. "Alone" is a start as today's, with one channel.

| Wait, at most | Refused | Wrong answer | Never | Late, after the limit | The adapter rescinded | Channel k rescinded | Stop asked for |
|---|---|---|---|---|---|---|---|
| S1. Today's steps to the offloads, 10 s each | as today | as today | as today | as today | as today | none there yet | as today |
| S2. What the switch can spread, 10 s | alone | alone, counted | start fails, the next is alone | the start is over; the bus had its channel closed | start fails | none yet | end from E1 |
| S3. The request for channels, 10 s | alone | more than asked: as many as asked. None: alone | start fails, the next is alone | as S2; the offers are withdrawn at the close | start fails | none yet | end |
| S4. The offers, 1 s for all | - | a number not asked for, or twice: ignored, counted | goes on with those that came; none: alone | stays unopened until the adapter ends | start fails | as one that never came | end |
| S5. Ring memory, no wait | no page: that lane is left out | - | - | - | - | - | - |
| S6. OPEN of channel k, 10 s | left out | as today (the bus) | start fails, the next is alone; its rings stay with the bus | the bus answers a late yes with a CLOSE | start fails | left out | end |
| S7. Key and table, 10 s | with UDP's kinds: once more without them. Again: see below | as refused | start fails, the next is alone | as S2 | start fails | start fails | end |
| S8. The filter, 10 s | as today | as today | as today | as today | start fails | start fails | end |

- **"The next is alone"** is new against the decision, which said "is tried again". A host
  that never answers one of these questions serves today's driver well; asked again and
  again, it would never have a network. The adapter remembers it for as long as its object
  lives: it is one start of 10 s, once.
- **A table that is refused for good:** the decision closes the other channels and goes on
  with one. Better: they stay open. The host then sends everything on channel 0, core 0
  passes it on as today, and each core still sends on its own lane. It is right because
  correctness never rests on the host, and it takes away a second way to close channels.
- **A does not wait for core k to attach.** A core that computes attaches late, and its
  frames lie in the ring meanwhile, as they do when it computes later. An interrupt before
  the attach is not lost (`vmbus_channel.hpp`).
- **Offers are told apart from an earlier start's** by the instance, the number, and a
  serial newer than the request.
- **Not all channels in a row:** numbers 1 and 3 without 2 are two lanes. The host's table
  holds the channel's number, ours the core's.
- **Core k sees "running" late.** A sets it before the filter is sent, and a frame that
  comes to a lane which has not seen it yet is kept in a slot, as today.

### The end

It begins by a stop, by a failure of any lane, by a rescind of any channel, or by a host
that is silent to a keepalive. Then always all lanes end.

| Step | A waits for | At most | Never, or refused | A lane fails meanwhile | A channel is rescinded meanwhile | Second in line |
|---|---|---|---|---|---|---|
| E1. The filter to nothing | the answer | 1 s | goes on | goes on | channel 0: straight to E4. Another: goes on | a second stop finds "stopping" and gets nothing |
| E2. "ending" to each lane, or "detached" where it is still "open" | no answer; it wakes core k | - | - | - | - | core k in a send: it is that core's own call, over before it looks |
| E3. HALT | the completion of its packet | 1 s | goes on | goes on | as E1 | - |
| E4. "last" to each lane: core k reads until the ring is empty, completes everything, waits up to 1 s for "sent", then detaches | each lane "detached" | none; a line after 5 s | see below | that lane detaches at once, and its frames count as failed | as a failure | a task that waits to receive is told `closed` by core k |
| E5. Revoke, when no lane has failed | nothing | - | - | left out, as today | left out | - |
| E6. CLOSE of the others, all at once, and their rings' memory | the bus | 10 s for all, 1 s more after a rescind | the bus keeps that lane's memory; "lost" | - | the bus has it | - |
| E7. CLOSE of channel 0 | the bus | 10 s | as E6 | - | - | - |
| E8. The receive buffer | the bus | 10 s; none if E7 had no answer | as today | - | - | - |

- **E4 has no limit,** as the decision has it: a core that computes has the rings, and
  nobody may have their memory while it does. The network is gone meanwhile, and a line
  says which core. This is the one wait on which the whole machine can stand.
- **Two words to a lane, "ending" and "last",** are new. Between them the host is told to
  stop, so that what a lane reads last is what the host sent last. The probe had one word
  and waited for 20 ms of silence, which rests on a time. Both assume that the host sends
  nothing on any channel once it has completed HALT; nobody has shown that. A frame that
  comes after all the same stays in a ring that nobody reads, and goes with the CLOSE.
- **E6 before E7 is an order of answers, not of calls:** the bus posts its messages in the
  order of its slots. So A asks for channel 0's CLOSE when the others' memory is back, or
  given up. The model has "the first channel closed before the others" as a violation.
- **Each lane's memory by itself:** a lane whose rings the host keeps leaves its frames and
  records with the bus (`hold`), as today's channel does. The adapter is "lost" while any
  lane is, and starts again when the bus holds nothing.
- **A stop that is canceled:** the states only go forward, so the next stop goes on where
  the last one was. Before E4 is over it cannot hand back any memory of the lanes.
- **The sum at worst:** 1 + 1 + 1 + 10 + 10 + 10 s with a silent host, and the time that a
  core computes. Today: 3 times 1 s and 2 times 10 s.

### What nobody can see

1. Whether HALT ends the sending on the further channels.
2. What Hyper-V does with a table when one of its channels is rescinded alone. We have not
   seen it. The model loses the frames until a new table comes.
3. Whether Hyper-V, as OpenVMM (`vmbus_channel/src/channel.rs`, `handle_close`), withdraws the further offers when channel 0 closes. Linux
   has code for a further channel that is rescinded, and no comment on when. If it did
   not, the next start would find old offers, whose serial is older than its request, and
   would go on with one channel after 1 s.
4. How long a core of a real program computes without a turn of its loop.

### Questions for the reader

1. Which state of a lane, met by which event, has no row here? Above all: core k's program
   ends while its lane is attached.
2. Is "the next is alone" kept too long, when the machine moves to another host?
3. E4: is there a way to take a channel from a core that computes, without its help? The
   host is done with the rings after the CLOSE; core k may still write to them.
4. Two words or one: what does "last" save, if question 1 above has the answer "no"?
5. May a core that never attached be left out of E2, or can its CAS and A's both win?

### Tests that follow

One for each cell that is no "-" or "as today", on the simulated host, which has each of
these faults (`hyperv_netvsp_channels_test`). Then random machines: 1 to 8 channels, a
fault drawn for each row, an end at any moment, with one question at the end: has any
memory gone back while the host could write to it? And with a lane's core that does not
turn for 1, 5 and 50 s.
