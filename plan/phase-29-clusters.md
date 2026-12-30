# Phase 29: Clusters

Several apps that act as one: they know who is active and who leads, call a function on the
one node that has it, and keep its data when that node is lost. Four products that compose,
each usable alone. No code exists yet; the first item is the design.

**Reached when** somebody who has never built a cluster writes, from the guide, a service of
three nodes that loses any one of them under load, its leader included, goes on, and gives
no wrong answer; the same program runs on Linux, Windows, KVM and Hyper-V, with members of
all four in one cluster; a member as small as a Raspberry Pi carries its share beside large
ones, and load moves between them; and the suite has its numbers.

## The owner's request

The owner, 2026-12-28, whole:

> Add to the plan (what is not already there):
>
> A client/server library for a distributed membership network.
> Intended to allow a cluster of apps to know who is active, to elect a leader and deal with leader loss, dealing with split-brain issues etc. Raft/Paxos/DHT/etc. are all on the table -- modern and scalable design is wanted.
> Compose in layers like the rest of VTR, from I/Oless protocol layer all the way to easy-enough-for-someone-with-no-clustering-experience APIs.
> Allow members to connect to each-other via QUIC or (as a fallback if QUIC fails, or simply an option if explicitly used) TCP.
>
> Also: a client/server library for a distributed 'executor' graph. Like in .NET orleans, an executor's address would be used to execute functions on the single node that owns that address.
>
> Also: a client/server library for a distributed 'object' graph. Like in .NET orleans, this is the persistence layer.
>
> Also: a binding to expose executor functions and object functions in a REST API.
>
> Each should be usable as its own 'product', but compose on top of each-other. These need not be the only three layers. Componentize as appropriate.
>
> This comes after M8

The owner, 2026-12-29, whole:

> Phase 29 Clusters needs to support nodes understanding each-others' health and capacity, so that a heterogenous set of members can all join as executors or object graph participants and have their load sized appropriately. A Raspberry Pi would be able to connect with an Opteron and contribute. There also needs to be support for migrating executors/objects across the cluster to balance load. (this is not yet defined in p29 yet, add it)
>
> Some components needed for this might be usable in your monitoring of Hyper-V's CPU/etc.

## What holds for every item

Claude's reading, all of it; item 1 may change it with a reason.

- **Each product has its user** (decision 0261): the protocol for somebody who builds a
  cluster of their own; the finished layer for somebody who never has. The second one never
  reads "quorum" before the first program runs, and still learns from one page what the
  cluster refuses to do when half of it is gone, and why.
- **Nothing is lost or done twice without a word.** Each promise (one owner for an address,
  one leader, a write that is kept) says what it rests on and what breaks it. A side without
  a majority refuses; it does not guess. What a caller learns when an answer never came is
  "maybe done", as in the database client.
- **Clocks are not trusted** for safety, only for speed, and the design says where.
- **Members prove who they are.** Traffic between members is encrypted and each side is
  authenticated, over QUIC and over TCP alike; what comes from a member is still untrusted
  input, and its parsers are fuzzed.
- **Scale:** no work for one message, timer, join or loss grows with all members or all
  addresses ("tens of thousands", `plan/rules.md`).
- **Members are unequal.** Processors, memory, disk, link and architecture differ from node to
  node, and nothing on the wire or in a placement rule supposes otherwise. A small node is
  a full member: it gets a small share, and does not slow the others down.
- **Tested on simulated time:** every protocol runs in the deterministic network with seeds:
  partitions (one-sided ones too), lost, late and doubled messages, crashes, restarts with
  and without their disk, slow nodes, clocks that jump. The recorded history is checked
  against the promise, not only the end state.
- **Speed kept:** each hot path has a benchmark when it lands, and a row in the suite.

## Items

- [ ] 1. The design, before any code: a decision record for each product, and the first
      program of each as its user writes it.
  - [ ] Research, from the papers and the projects' own documents: failure detection and
        membership (SWIM and Lifeguard, HyParView, Rapid); agreement (Raft with pre-vote,
        check-quorum, learners and changes of membership; Multi-Paxos and its flexible
        quorums; EPaxos); placement (consistent and rendezvous hashing, a DHT, a directory);
        how Orleans, Akka Cluster, Service Fabric, etcd, Consul and FoundationDB fail, by
        their own reports and by Jepsen's; load balance over unequal nodes (weighted
        rendezvous hashing, two random choices, Orleans' resource-optimized placement and
        its rebalancing of activations, Service Fabric's balancer), and how each one keeps
        from moving things back and forth.
  - [ ] What each layer promises, and at how many members: a small group that agrees beside a
        large one that only knows of each other is the likely shape, to be shown or refuted.
  - [ ] The split into components, and which of them is useful to somebody with no cluster.
  - [ ] A fresh reader judges it by the owner's words (`anti-monkeys-paw`).
- [ ] 2. **Membership**: who is active.
  - [ ] The protocol without I/O: join, leave, suspicion, loss, a member that comes back
        under its old name; metadata that members tell of themselves.
  - [ ] First contact: a list of addresses, DNS, mDNS on a local network.
  - [ ] Clients: an app that uses the cluster and is no member of it.
- [ ] 3. **Agreement and the leader**: one leader, its loss, both sides of a split.
  - [ ] The protocol without I/O, with a log and snapshots on a storage interface (memory,
        a file, a block device).
  - [ ] Leadership as its user sees it: told when it begins and when it ends, with a number
        that only grows, so that storage can refuse an old leader (a fencing token).
  - [ ] Members added, removed and replaced while it runs; a majority lost for good: what an
        operator does, and what it costs.
  - [ ] A small replicated store for settings and locks, if the design finds that it is a
        product of its own.
- [ ] 4. **Connections between members**: QUIC; TCP with TLS when QUIC fails, or when the
      program says so.
  - [ ] When QUIC counts as failed, how it is tried again, and no member that flaps between
        the two; one test suite passes over both.
  - [ ] Certificates of members: made for a first trial without a word from the user, given by
        an operator in earnest, renewed without a stop.
- [ ] 5. **The easy layer**: a cluster from one call, on Linux, Windows and in an image, with a
      simulated cluster for the user's own tests, and what an operator looks at (who is here,
      who leads, why somebody left).
- [ ] 6. **Executors with an address**: a function runs on the one node that owns the address.
  - [ ] Typed calls from any node and from clients; an executor starts at its first call and
        ends when it is idle; one call at a time unless its author allows more.
  - [ ] Placement and moving: nodes that join, leave and die; where an address is found, and
        how a stale answer is noticed.
  - [ ] Two nodes that both believe they own an address: what the design makes impossible,
        what it notices, and what the guide says.
  - [ ] Timers and reminders that outlive a node; streams, if the design wants them.
  - [ ] Two versions of a program in one cluster during an update.
- [ ] 7. **Objects that are kept**: the persistence layer.
  - [ ] An object's state is read when it is first used and written with a version, so an old
        owner cannot overwrite a new one.
  - [ ] Storage behind one interface: memory for tests, PostgreSQL by the client of phase 12r,
        then the store of [phase 12e](phase-12e-transactional-store.md) when it exists.
  - [ ] Usable without executors, and executors without it.
- [ ] 8. **Health, capacity and balance** (the owner, 2026-12-29; the sub-items are Claude's
      reading). A Raspberry Pi and a large server are in one cluster, and each carries what it
      can.
  - [ ] What a node can give and how loaded it is, as a component that is useful without a
        cluster: processors and how busy they are, memory, storage, on Linux, on Windows and in
        an image. It begins with what [phase 12r](phase-12r-benchmark-suite.md) builds to see
        how busy an image is on Hyper-V.
  - [ ] Processors that differ are made comparable by work that was done, not by counting
        cores or megahertz; the design says how.
  - [ ] Health is more than here or gone: a node that is slow, short of memory, throttled by
        heat or about to stop says so or is noticed, and gets less before it gets nothing.
  - [ ] Each member knows these of the others cheaply and somewhat late: what a decision on
        old numbers costs is bounded (a herd that all goes to the node that was idle a second
        ago). A member's word about itself is a claim: one that boasts can't draw all calls.
  - [ ] A new executor or object goes to a node by capacity and load; its author can say
        what it needs (memory, a device, a place near its data), and a node can say what it
        never takes. One that fits nowhere is refused with the reason.
  - [ ] Executors and objects move while they are used, to balance load, to empty a node before
        it stops, and onto a node that has just joined. Calls under way end at the old node or
        go on at the new one, never in both; a caller sees a delay and no error; state goes
        along or is read again, between architectures too.
  - [ ] Moving costs, so it is worth it or does not happen: a bound on moves at once, no
        moving back and forth, one very busy address that no move helps is named to the
        operator.
  - [ ] What an operator sees and may do: each node's share and why, the last moves, a node
        drained by hand, a weight set by hand.
  - [ ] Shown on simulated time with nodes 1 : 50 apart: each one's load is near its share,
        the tail of the latency is not the small node's, and a node that slows down or leaves
        does not topple the next. Then a Pi 3B under QEMU beside the PC.
- [ ] 9. **REST for both**: executor and object functions as routes of `web`, with their
      addresses in the path, typed bodies, errors as the web layer's own (a node lost, maybe
      done, a version that changed), and a guard for each function. Nothing is reachable from
      outside unless its author says so.
- [ ] 10. **On every host**: members on Linux, Windows, KVM and Hyper-V in one cluster; an hour
      with nodes killed at random, memory level.
- [ ] 11. **Numbers**: calls a second and latency for an address on this node and on another,
      the time without a leader after a loss, traffic of an idle cluster at 3, 100 and 1,000
      members (simulated), how long a call waits for an executor that moves, and how soon a
      new node carries its share; beside Orleans for calls, by the suite's rules.
- [ ] 12. **Shown**: a guide for each product and one showcase in which a node is pulled while
      visitors watch.

## The owner's part

Nothing waits for the owner. A cluster over several real machines is a check for when a
second one may take part; until then members are processes and virtual machines on one.
