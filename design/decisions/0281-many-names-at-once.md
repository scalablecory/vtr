# 0281: Many names at once

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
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
   (`dns::machine_resolver`: `net::resolver` and the two `system_resolver`s). Never more
   than 12 are open, which are a stack's 16 sockets less the 4 that a `net::machine`
   needs; `net::resolver` does the same sum with the number that the program has set. A
   port is to one server. It takes questions for a youth `t` and closes with its last one,
   which lasts 10 s at most (three waits, so that a late answer to the first asking still
   counts). What stood in the pace's line on its way, and would last longer, stays all the
   same while there is a socket for another port. With none left it asks the rest as a new
   question from another port, and an answer to the old one is lost. (At first it always
   moved: of 6,000 names in 4 s, from a server that takes 7 s, 5,228 were found, with 8 of
   the 12 ports open. Now all are, also of 20,000. To wait until somebody had asked for a
   socket in vain was tried too: under 24,000 names in 16 s, of a server that says
   nothing, a port then took questions for 4.65 s, and with this rule 2.0 s.) A question
   stays too while its port is the youngest, since it would only come back to it; and a
   port that takes a question when it is old stays open for that question's 10 s. Without
   these two, one name a second from a server that takes 5 s was found 15 times of 120
   when there was one port, and now each time. Each of `s` servers has `r` ports in
   reserve, and a port of the reserve is opened only when its server has no young one. So
   they begin `t` apart, and with `t` = 10 s / (`r` - 1) the first has closed when the
   last grows old. The ports beyond `s` times `r` are for whoever comes, one for each
   question; after those a question joins the young port with the fewest.

   | ports, servers | for whoever comes | reserve of each | a port takes questions for |
   |---|---|---|---|
   | 12, 1 | 6 | 6 | 2 s |
   | 12, 2 | 0 | 6 | 2 s |
   | 12, 3 | 0 | 4 | 3.4 s |
   | 4, 1 | 0 | 4 | 3.4 s |
   | 2, 1 | 0 | 2 | 10 s |

   With three servers 2 s would need 18 ports, or a question that leaves its port after 6 s.
   The second was built and taken back: a server that needs more than 6 s for a name was
   then not heard, though its answer came.

   A system may give fewer sockets than that. Then the youngest port takes questions
   alone until the others have closed: 12 s at most, with 4 sockets and one server. **With
   fewer than two sockets for each server there is no bound**, and questions to two
   servers may share a port: the lookup is worth more than the port.
2. **What a forger has to guess for one question stays the same.** Port and ID are drawn
   at random, an answer counts for the one question that it repeats, and two questions on
   one port to one server never have the same ID. Three things get worse:
   - Who has found out one port needs only the ID, one of 65,536, for each question on it.
     Hence the short youth, and the port that no other server learns.
   - A port stands open before the question that he waits for: he can look for it before
     he makes somebody ask, for as long as the port takes questions.
   - A crowd's questions are on fewer ports, so what he finds is worth more.
3. **One lookup reads a port for all on it.** When it ends (answered, canceled, by an
   exception, or because its frame is destroyed) the next one reads. There is no task in
   the background that would have to be started, stopped and waited for.
4. **An ICMP report on a shared port ends no question.** It does not say whose datagram it
   is about, and anybody can forge one.
5. **One question for one name and type**, whose answer all get who want it meanwhile. A
   hundred identical questions make a forged answer a hundred times as likely (RFC 5452
   5). **The question outlives its asker.** It is a coroutine of its own, which the first
   lookup starts and all wait for, so its port, its ID, its waits and its connection stay
   when a lookup goes. The last lookup that goes ends it. At first the question passed to
   the next lookup, which asked anew: then a row of requests, each with less patience than
   the server needs, never had an answer after one lost packet.
   That a server was silent, or a socket missing, is told to those that have waited for
   half of the question's time at least. For the others it is asked once more, after the
   second for which RFC 9520 3.2 wants the failure remembered; by its end they have waited
   for all of it, so there is no third. Beside a dead server a lookup so ends after 16 s
   at the worst (5, 1 and 10), where alone it ends after 10. With two dead servers these
   are 30.75 and 20 s, with three 45.75 and 30. A failure that has happened
   again and is remembered for longer is told to all, as it is to a lookup that begins
   then. An exception goes to the lookup that has waited longest.
   What sharing still costs is that one lost packet is lost for all who wait for it, until
   the question leaves again after 2 s.
6. **A pace: 64 questions at once, then one each 0.5 ms**, first askings and repeated ones
   in one line. That is a rate and not a resource, so 0124 does not forbid the wait: it
   ends at a known time. A lookup that goes meanwhile has used nothing. One that stands in
   the line to ask again listens, and does not ask when its answer comes.
7. **`dns::resolver` alone has none of this**: no byte and no branch. GCC 14 makes the
   same machine code of it as before this record, and Clang 20 code of the same size, in
   which two registers have changed places (`-O2`). That compares the resolver over one
   `dns::writer`: the same batch gave the writer a guard, which the resolver pays with 5
   bytes (Clang) or some 50 (GCC).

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

Without the rule of item 1 (a question took a port of its own while fewer than 12 *young*
ones were open), 5 slow names a second, 16 sockets, on the simulated network:

| | without | with |
|---|---|---|
| the longest that a port took questions | 118 s | 1.8 s |
| sockets that lookups held | 16 of 16 | 11 |
| ports that two servers saw, of all | 12 of 24 | 0 of 4 |
| a lookup beside one that asks again each second, server takes 1.2 s | never, in 120 s | 1.2 s |

The price: twelve questions at once had a port each, and now the first six have (with two
and three servers, one for each server).

What the question of its own changed (12 ports, on the simulated network). The first two
rows: a request each 100 ms, limit 1 s, server 300 ms, the first packet lost.

| | passed on | outlives its asker |
|---|---|---|
| not found of 600, a name each | 1 | 1 |
| not found of 600, one name | 600 | 14 |
| the longest wait, one server that is dead | 19.9 s | 16 s |
| 16,000 lookups of one name canceled at once | 1.6 s | 0.007 s |
| the longest that a port took questions, 1,500 slow names a second | 10.7 s | 2.0 s |

It costs an image 2.2 KB.

**The question's frame** comes from the pool that all coroutine frames come from, the
default one, when the first lookup for a name begins, and goes back when the question
ends. In `fridge_uefi` (Clang, `kvm-x86_64`) it has 3,992 bytes. 3,480 of them are the
frame of the resolver's lookup, which Clang puts inside and which each lookup had before;
the rest is mostly the copy of the name. A lookup that only waits has a frame of 512 bytes
for that. GCC makes the resolver's frames one by one. A `web::client`'s new connection
takes two blocks more from the pool with Clang (28 for 26) and six with GCC (49 for 43).
Without memory for the question's frame the lookup that would begin it throws
`out_of_space`, as for its own frame, and nothing of the question is left; the next lookup
tries to begin one. Without memory for a frame below it, the question lives and the lookup
that has waited longest throws; for the others it is asked anew, at once, so with no
memory at all each of them throws in the same moment.

**What an image pays.** `fridge_uefi` (`kvm-x86_64`) looks up one name now and then. It
grows by 16.5 KB of code (506,626 to 523,138 bytes; `qemu-aarch64` 14.5 KB) and 0.5 KB of
constants, and by nothing in `.data` and `.bss`. By function:

| part | bytes | used with one lookup at a time |
|---|---|---|
| one question for one name (`put`, `ask`, `same_questions`) | 5,500 | yes, but for `threw` (195) |
| places on ports, the turn to read (`shared_ports`) | 3,880 | yes; the handing on finds nobody |
| the places, the turns and the pace in `resolver::ask` | 3,722 | in part |
| listening in the pace's line (`listen_in_line`, `keep`) | 2,320 | **no** |
| a turn in that line (`turn::leave`, its end) | 231 | leaves at once |
| constructors, the number of ports, `take_servers`, the rest | 680 | yes |

Of the search for services nothing is in it. So 2.3 KB are linked and never run unless
more than 64 questions leave at once: whether a program will do that is not known when it
is compiled. A `net::resolver` with a compile-time choice for "one at a time" would save
them and is not built: it would be a limit to know of.

## Not done

- A datagram that io_uring has taken for a receive whose task is destroyed is lost, though
  it may be the answer of another lookup, which asks again after 2 s. A cancel token does
  not have that. On IOCP none was lost. To mend it the receive would have to belong to the
  port.

- The TCP connections for truncated answers have no pace of their own.
- A lookup that is started behind a thousand others waits its turn, 0.47 s, though it may
  matter more: nothing says which one does.

## Evidence

- `libraries/net/dns/tests/dns_shared_ports_test.cpp`: each lookup of a crowd compared
  with the same one on a port of its own, end and nanosecond.
- `libraries/net/dns/tests/dns_crowd_ports_test.cpp`: the bounds of item 1 over three
  minutes of silent servers, with 16, 8 and 4 sockets and one to three servers; 6,000
  names in 4 s from a server that takes 7 or 9 s; an answer that comes when no buffer is
  free.
- `libraries/net/dns/tests/dns_crowd_model_test.cpp`: two minutes of names that many want,
  at random, with the pace and 16 sockets, against what their servers say.
- `hal/linux/dns-linux/tests/dns_linux_dropped_test.cpp` and `dns_windows_test`: the task
  that reads destroyed, on the systems' own sockets.
- `libraries/net/dns/tests/dns_crowd_test.cpp`: rows of requests for one name against a
  name each, with a first packet lost; the end of a question at every quarter of a
  millisecond, canceled and destroyed; every moment of joining beside a dead server.
- `libraries/net/dns/tests/dns_crowd_memory_test.cpp`: each frame refused in turn, by its
  size, while five lookups of one name begin.
- `libraries/net/dns/tests/dns_pace_test.cpp`, and
  `libraries/net/net-config/tests/net_config_machine_crowd.cpp`.
