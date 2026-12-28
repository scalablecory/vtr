# 0281: Many names at once

- Status: proposed
- Date: 2026-12-28
- Phase: 12m
- Governs: `libraries/net/dns/`, `libraries/net/net-config/`, `hal/linux/dns-linux/`,
  `hal/windows/dns-windows/`

## Context

A program looks up a hundred names at once: a crawler, a page with a hundred pictures from
as many hosts, a monitor of a company's machines. On a `net::machine` 14 of the hundred
were found and 86 lookups ended at once with "this machine has no socket or buffer free".
Each question had a UDP socket of its own, for its random port (RFC 5452 9.2), and a stack
has 16.

The owner's direction (`INTENT.md`, "Limits"): "If nobody configures a limit, there is
none". And decision 0124: what runs out fails at once, and nobody waits for it. A
`net::stack`'s number of sockets is not this library's to change, and a process's
descriptors end somewhere too.

## Decision

1. **Questions share ports**, in the resolvers that take their servers from the machine
   (`dns::machine_resolver`: `net::resolver` and the two `system_resolver`s). While fewer
   than 12 ports are open, a question gets one of its own; then it joins the one with the
   fewest questions. 12 are a stack's 16 sockets less the 4 that a `net::machine` needs,
   and `net::resolver` does the same sum with the number that the program has set.
2. **What a forger has to guess stays the same.** Port and ID of each question are drawn
   at random, an answer counts for the one question that it repeats, and two questions on
   one port to one server never have the same ID. What gets worse: who has found out one
   port needs only the ID, for each question on it. So a port takes questions for 2 s
   only.
3. **One lookup reads a port for all on it.** When it ends (answered, canceled, by an
   exception, or because its frame is destroyed) the next one reads. There is no task in
   the background that would have to be started, stopped and waited for.
4. **An ICMP report on a shared port ends no question.** It does not say whose datagram it
   is about, and anybody can forge one.
5. **One question for one name and type**, whose answer all get who want it meanwhile. A
   hundred identical questions make a forged answer a hundred times as likely (RFC 5452
   5). When the lookup that asks goes without an answer, the one that has waited longest
   asks anew. What it has waited is lost to it: the alternative, to hand the open question
   over, needs a question that belongs to no lookup.
6. **A pace: 64 questions at once, then one each 0.5 ms**, first askings and repeated ones
   in one line. That is a rate and not a resource, so 0124 does not forbid the wait: it
   ends at a known time. A lookup that goes meanwhile has used nothing.
7. **`dns::resolver` alone has none of this**: no byte and no branch.

## Alternatives, with numbers

A hundred names, 5 ms to the server and as much back, on the simulated network:

| | found | the last after |
|---|---|---|
| as it was, 16 sockets | 14 | |
| 100 sockets and more (2,000) | 100 | 14 ms |
| shared ports | 100 | 14 ms |
| shared ports and the pace | 100 | under 33 ms |

- *Questions wait for a free socket.* 0124 forbids it, and twelve questions to a dead
  first server would hold up all others for seconds.
- *More sockets for everybody.* 504 bytes for each in every image, and a higher number is
  a limit too.

A thousand names, without a pace and with one of each kind (100 at once, then one question
in each gap; 5 ms and 25 ms to the server):

| gap | found | the last after |
|---|---|---|
| none | 768 | 6.0 s and 6.1 s |
| 0.1 ms | 1000 | 0.10 s and 2.08 s |
| 0.3 ms | 1000 | 0.28 s and 0.32 s |
| 1 ms | 1000 | 0.91 s and 0.95 s |

The 232 were lost in the 256 places of our own card's queue, and those who asked again did
so together. 64 and 0.5 ms are chosen on the careful side of these: `dnsmasq`, the name
server of many routers, takes 150 questions at once unless it is told otherwise (its
manual, `--dns-forward-max`). It was not measured against a real router.

## Not done

- The TCP connections for truncated answers have no pace of their own.
- A lookup that is started behind a thousand others waits its turn, 0.47 s, though it may
  matter more: nothing says which one does.

## Evidence

- `libraries/net/dns/tests/dns_shared_ports_test.cpp`: each lookup of a crowd compared
  with the same one on a port of its own, end and nanosecond.
- `libraries/net/dns/tests/dns_pace_test.cpp`, `dns_crowd_test.cpp` beside it, and
  `libraries/net/net-config/tests/net_config_machine_crowd.cpp`.
