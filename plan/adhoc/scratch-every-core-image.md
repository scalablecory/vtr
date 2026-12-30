# A program on every core of an image: scratch design

Phase 12r batch 10, decision 0289 (its Consequences: frames are led to their core by a
hash). Removed in a commit before the last report. **State:** a design, nothing built.
What follows from reading alone is marked (read).

## What a user writes

The program is the one for Linux, and so are its arguments. The call has the board and the
machine's settings in front, as `net::machine net(board, config)` has them for one core:

```cpp
net::run_on_every_core(board, {.hostname = "shop"},
                       [](auto& net, auto& stock) { return serve_shop(net, stock); }, stock);
```

Different from Linux, all in `app_main` and none in the program: the board and the
settings. Two limits that a program can notice are at the end.

## Who owns what

| Thing | Owner |
|---|---|
| the card, its interrupts, its one queue | core 0 |
| DHCP, DHCPv6, duplicate address detection, the look at the cable | core 0 |
| the address as such | core 0 decides; the others take a copy |
| TCP connections, sockets, neighbor table, timers, loop, pools | each core its own |
| `.local` name | the core whose program asked for it (`web::serve`: one of them) |

Each core has a whole `net::machine`, of one type, over a `shared_card`. On core 0 that is
the real card. On the others it is two rings. `machine` has the difference behind
`if constexpr (shared_card)`, so a machine of one core stays the same to the byte.

## How a frame finds its core

`net::steer` (`vtr/net/steering.hpp`, in use by `multiqueue-http`) names the owner: for a
local port from 49152 on `port % cores`, else a keyed hash of the addresses and ports. A
stack takes only ephemeral ports of its own share, so the answers to what a core opens
come back to it without a table. ARP answers, router advertisements and address conflicts
go to every core. ARP requests, pings and all else stay with the core that has the queue.
Multicast and broadcast datagrams go to every core too, which `steer` does not do yet:
mDNS and DHCP have a socket on one core only.

`steer` assumes that every core listens at every port. A program may listen on one core,
or begin later on some. So an owner that does not know the frame passes it to the next
core:

- **known:** the stack has the connection; or it is a SYN and the stack listens there; or
  an ACK with a valid SYN cookie; or a datagram for a bound port.
- After all cores have been asked, the last one gives it to its stack, which answers with
  a reset or "port unreachable" as one machine does.

No table and no state, so nothing that a stranger can fill. A stranger's stray segment
costs `cores` copies instead of one. A connection stays findable when another core begins
to listen at its port, and when a core has left.

## What crosses cores

| From | To | What | How |
|---|---|---|---|
| any | the owner | a received frame, copied | `sync::mpsc_ring`, 256 frames |
| any | core 0 | a frame to send, copied | the same, a second ring |
| core 0 | all | address, gateway, name servers, cable, "another network" | a guarded record and a version |
| any | all | the stop; the first failure; ports in use, open connections | atomics, `sync::guarded` |

Leases stay on their core (0029). Order: a cell is published with release and read with
acquire (`rings.hpp`, model-checked). The version is stored with release after the record.
A core that is about to sleep sets its `sync::wake_flag`, a full fence follows, and then
it looks at its rings, the version and the stop again. Who writes does the opposite order,
and rings by an interrupt only if the flag is set. The halt itself looks at the pending
word with interrupts off (`idle_source::wait`), so no ring is lost there (read).

`sync::guarded` waits in the kernel today. In an image it spins; nobody is preempted
inside.

An exception cannot leave its core in an image: the runtime panics when another core lets
it go (`cxxabi`, `wrong_core`). So a failure crosses as its kind, code and domain, and is
thrown anew. `web::detail::made_once` passes an exception_ptr between cores and needs the
same.

## When a ring is full

A received frame is dropped and counted, as a card with a full ring does; TCP sends it
again. A frame to send is refused with `no_buffer_space`, which is what a card with a full
queue says, and the stack tries again later. Core 0 takes frames out only while the card
has room. Nobody waits for another core, so there is no circle of waits.

## Waits

| Who waits | For whom | At most |
|---|---|---|
| core 0, at the start | the other cores to run | the platform's bound; one that does not answer is left out |
| a core's first connect | the address, from core 0 | `patience`, as on one core |
| `sync::guarded` | another core inside `with` | a few instructions, or as long as the hypervisor takes that core away |
| core 0, at the end | the others to leave their network | theirs: 1 s to drain, 10 s in all |

## The end

`end_all` sets the stop and rings every core. A core whose program has ended closes its
connections while core 0 still carries its frames, and then shuts its ring; frames for it
go on to the next core. Core 0's network leaves last: it gives the address back when all
others have left. If a core throws, the others are stopped and core 0 throws the same
kind.

A core that has stopped is parked, so that a second call can use it. A program that never
ends on one core keeps the call from returning, as on Linux; a line names the core.

## A queue for each core (step 3) and Hyper-V (step 4)

With a queue pair for each core each `shared_card` has its own queue, receives and sends
there, and passes on only what the host put in the wrong one. Hyper-V has one channel, so
it is the first form. `hal/` cannot name a platform, so its board is given the two
functions that start a core and ring one.

## What a program can notice

- Two cores may `bind` one UDP port, which fails on Linux. A datagram goes to one of them.
- Fragments of a datagram go to the core of the addresses' hash (`steering.hpp`). A socket
  that only another core has does not get that datagram. TCP is never fragmented by peers.
- A connection is not given to the core that has the fewest, but by the hash (0289 says
  so). Nor is it moved from a core that computes: it waits for that core.
- A listener at a port from 49152 on has all its connections on one core.

## Order

1. `stack::knows`, `steer` for multicast; `sync::guarded` and failures in an image.
2. `shared_card`, the copied address, the machine; a hosted test with cores in turns.
3. `run_on_every_core` for a board; the image with 4 processors; the network contract.
4. `web::serve`, HTTPS; virtio queues; `hyperv-board`.
