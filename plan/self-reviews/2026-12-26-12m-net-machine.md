# Self-review: `net::machine`, a computer without an operating system on the network

- **Date:** 2026-12-26
- **Task:** `net::machine` in `net-config`, the fridge as an image, additions below it in
  `netstack`, `network`, `dns`, `tls-connect` and `web-client`; two readings and repairs.
- **Plan item:** 12m, the shared item's part A; decision 0261, slice 5.
- **Branch:** `worktree-agent-a5af973135f0713e4`, 7f8fa4086 to f0b38ef99; merged as
  7704e9038.
- **The lead's notes:** conflicts where both sides added (the freestanding probe,
  `errors_of(web::error)`, `tls-connect`'s CHANGELOG and case count, 0261, the notes).
  Points A to F stand. The check round had not started when this was written.

## Three questions of the lead

### What a page of tables would have shown before the first file

My scratch plan had 19 lines: types, members, an order. It named no stranger, no wait and
no lifetime. This is hindsight, so the counts are upper bounds.

| Finding, first reading | The row that asks for it |
|---|---|
| 1. `run` returns hours after its end | waits: who ends the last one? A router's word armed a timer during the leave |
| 2. the old IPv6 address stays in another network | outlives: an address and its network |
| 8. a kept resolver gives the last network's names | outlives: the same row |
| 9. a detached task connects after the end, and waits 30 s | outlives, and waits |
| 5. a start without a cable: no check, no question | none of the four; a table of *events against states* |
| 7. a datagram under the old address | the same fifth table: what may still go out in each state |
| 3, 4, 6, 10. a wrong reason, a server asked too early, a limit missed by 0.2 s, careless configs | none |

**The four tables: 4 of 10. With the fifth: 6 of 10.** Second reading:

| Finding | The row |
|---|---|
| A. a sleeping task uses a machine that is gone | outlives |
| B. a task that tries again at once lets nothing else run | waits: which refusals do not wait at all? |
| D. a router that tells of no prefix costs the connections | strangers: what may a *second* router cause? |
| C. an address counts as checked with the cable out | events against states |
| E, F. several short pulls; six questions after one | the same, with each event *twice* |

**3 of 6, and all 6 with the fifth table.** For something that lives through events (a
cable, a sleep, another network) the fifth is the most useful one: states down, events
across, in each cell what goes out, what is kept and what ends; then each event a second
time before the first is dealt with.

C to F were in what I had written that morning to repair 2 and 5. The question "what does
the machine say, and to whom, while the cable is out?" would have given the repair its
final shape (the stack is told of the cable) the first time.

### What of the 24 minutes of gate was avoidable

The gate of eight components took 24 min 18 s in 37 steps. From its log:

| Part | Time | Avoidable |
|---|---|---|
| builds, linux-gcc, linux-clang, linux-asan, one after another | 2:57, 4:05, 5:07 | up to 7 minutes: side by side the longest is 5:07 |
| `network-testing`, in which I had changed nothing | 57 s | all of it: I named it from habit |
| precheck, lint, `deps` | 1:47, 1:42, 2:20 | no: they were due once |
| tests on three compilers | 1:24 | no |
| standalone, and the rest | about 4 minutes | no, but for the above |

- **About 8 of 24 minutes**, nearly all for one reason: I did not build the presets side
  by side after merging main, which `vtr-worker.md` asks for. The sibling batch did the
  same.
- **The second gate cost more than it had to.** I gated `netstack` alone, since
  `vtr-worker.md` says that it took 21 minutes. It took 11 min 30 s, of which lint and
  `deps`, just passed, were 4 min 40 s.
- **A defect was found two hours late.** clang-tidy's one finding (`machine_stream.hpp`)
  was in the commit of 10:11, and I ran `gate --only release,lint` first at 12:20. The
  rule "after a component's first code commit" exists; I had put it off to the end.

### For who builds `coffee.local` on Linux and Windows (0261's G)

What `machine_name` and `service_browser` take from the machine's own stack, by reading
their code. Lines marked (try) are what I expect and have not tried.

| They lean on | There |
|---|---|
| `stack::udp_bind(5353)`, and `join_group`, `set_ttl(255)` | `net::network` can say none of it: its `bind(at)` has no group, no TTL, no shared port. `uring::udp6_options` has only `reuse_address`; the web host sets the rest by hand (`host_mdns.hpp`) |
| `stack::interface()`: *one* address, and `on_link` | a laptop has a cable, a wireless network, a VPN and virtual ones. `mdns` lists several interfaces as not supported |
| a stack that never hears itself | a system gives a sender its own multicast by default. `from_self` drops what comes from our address and port 5353, so a second program here is not heard either |
| port 5353 for itself, `address_in_use` if not | the system's responder is often there already (Avahi, Windows). A unicast answer to a shared port usually reaches only the first socket bound to it, so who is not the first does not ask for one (RFC 6762 15.1) |
| looking at the address each second, and `cable_in()` by hand | the systems tell: rtnetlink, `iphelper`'s `change_watch` |
| `io::ipv4_endpoint` all through | a `net::network`'s sockets speak `io::ipv6_endpoint`, IPv4 mapped |

Where they will be surprised:

1. **`net::machine` is a network too, and does not tell its `machine_name` of the cable.**
   I left that out: unless the program calls `cable_in()`, a machine that comes back with
   the same address does not ask again whether its name is taken. RFC 6762 10.2 has a MUST
   for it ("has not been continuously connected"). Whatever tells the name of a change on
   Linux should be a part that `net::machine` has as well.
2. **Two programs of one computer that want one name are not in conflict:** they give the
   same address, and identical data never is one (RFC 6762 9). The one that ends says
   goodbye, and the other then has one second to say that the name stays (10.1; 6.6 has a
   MUST). Ours cannot: `from_self` drops the goodbye before it is read.
3. **`trouble::not_sent` means less there.** The stack refuses a message that cannot go
   out; a system takes it and says nothing (try).
4. **`find` needs no port 5353**, for it asks from a port of its own. It can work where a
   name cannot be had; keep the two apart in what they throw.
5. **The Windows tests will not let them bind 5353:** the guard in `iocp`'s tests refuses
   it off loopback, so that no firewall window opens. The made-up network has to carry it.
6. **The goodbye comes before the machine leaves.** `net::run` calls `leave` when the
   program's tasks are done; a detached `run` of a name loses its goodbye.

The three tests to write first, each on a made-up network, then in a namespace on Linux:

1. **Two programs on one computer are both called coffee, and one ends.** The other is
   still found a minute later. With it: the system's responder is there first.
2. **A computer with two interfaces, whose first one goes away.** A neighbor on each finds
   it by the right address; after the change it asks there again, and nobody is given the
   old address. Then the same change twice within a second.
3. **Port 5353 cannot be had at all.** `find` still answers, the name says why there is
   none, and `run` ends in a bounded time when it is stopped.

## Process

- Four hours from the scratch plan (09:20) to the report (13:22). `net::machine` stood
  after 51 minutes, the guide after 78; the first repairs came at 11:20, the second at
  11:44. The last 85 minutes were mutations, merges and gates.
- Right: the fridge ran in QEMU before the guide was written, and the lead had its program
  early. Right: the reader's probes became tests that were seen to fail first.
- I would write the five tables first, then the test of the leave over 240 seeds. It is
  the test that I trust most, and the first reading had to ask for it.

## Inefficiency

- Main was merged three times in the last 100 minutes. One of them made every preset out
  of date just before the gate.
- `PLAN.md` conflicted each time. `plan.py resolve` settles it, but only after the other
  plan files are staged, and I ran it too early once.

## Rework

| What | Cause |
|---|---|
| 25 mutants in the last hour; `self_reach.hpp` had none until then | entries were not written beside their tests |
| Two of them survived: the last bytes before the end, a torn body | the end was tested for its time, not for what arrives |
| Three numbers of README, guide and 0261 were old | the object grew by 48 bytes in the last repair; the image prints its size and nothing compares it with the text |
| `tls-connect`'s new branch had no mutant, its CHANGELOG no word on the guide | I looked for it under `libraries/net/`, and took "none" for an answer |
| A commit message said "frames unchanged", which I had not measured | written by a script beside the run that was to show it; seen before the commit |

## The work product

- `machine_impl.hpp` has the cable's logic spread over `watch`, `cable_moved`,
  `forget_network`, `look_at_confirmation` and `look_at_routers`, with eight members of
  state. A plain function of state, event and time, as `ntp`'s engine is, would be the
  fifth table in code, and testable without a network. Worth doing before a second kind of
  link (wireless), not now.
- The phantom neighbor (`self_reach.hpp`, 180 lines) goes when the stack has a loopback.
- `look_at_link` with state that the caller keeps was right: it costs others nothing.

## Scripts and tools

- **`tools/usage/numbers.py`**, or a mode of `usage.py`: a number in a README names the
  test that prints it, and the test's run compares them. It would have found the three.
- **`check.py warm NAMES`** (the sibling's proposal) is the 7 minutes above.
- **`mutate.py --uncovered`**: the functions of a branch's diff in which no entry lies. I
  counted entries per file by hand, and that is how `self_reach.hpp` came up.

## Instructions

- `vtr-worker.md`: "Gate netstack and quic each alone [...] netstack took 21 minutes". It
  is 11 now, and with others it shares lint and `deps`.
- `vtr-worker.md`, "gate each group as it is finished": in a layer that is repaired to the
  end no group is finished before it, as the sibling's review says too.

## Recommendations

1. **skill (`new-library`):** a fifth table, events against states, each event also twice;
   for whatever lives through a cable, a sleep or another network.
2. **prompt:** the brief for G carries the table, the six surprises and the three tests
   above, and asks first how a `net::network` offers a group.
3. **code:** `net::machine` tells its `machine_name` that the cable is back (an open item
   for 12m). Until then its guide should say that the program calls `cable_in()`.
4. **agent (`vtr-worker.md`):** the sentence on netstack's gate; "the presets side by
   side" repeated beside "merge main before the closing gate", where it is forgotten.
5. **tool:** `mutate.py --uncovered`, and a check of the numbers that a test prints.
