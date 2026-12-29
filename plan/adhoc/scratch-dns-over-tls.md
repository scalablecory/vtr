# Scratch: DNS over TLS and EDNS(0)

Phase 11d's first half, decision 0284. Step 1 is this design, before any code; step 2 the
core, the driver and the composed call. Removed before the report.

- [x] Step 1: the design, sent to the lead; accepted with ten changes, which are in "What
      changed" below and win over the sections after it.
- [ ] Step 2, in this order: the core with its compliance rows, its model and its fuzz
      target; EDNS over UDP against dnsmasq; the connection; the composed call; the twin;
      the real TLS peer. A reader each for the core and the connection, then the mutants.

## Where it stands (paused 2026-12-28)

**Done and committed:** the core and its reader's findings; EDNS over UDP; the kept
connections (c8e3617c4, 060d72c99), whose tests passed on linux-gcc, linux-clang and
linux-asan before the files were renamed, and on linux-gcc after it. `precheck` of
dns-over-tls fails in its release step: no example, benchmark or footprint gate yet.

**Not run:** any gate, `ci.sh deps` whole, mutation entries of dns-over-tls (none written:
they wait for the reader), the qemu-aarch64 footprint, dns-windows on windows-clang. The
`hello_web` footprint on kvm-x86_64 was taken before the last edits to `resolver.hpp`.

**Next: the reader's findings on the connection, then the composed call.** Of the composed
call nothing is written. Its shape, from reading what it stands on (not compiled):

- `over_tls<Plain>` holds the servers (texts copied: a setting's text may be gone), the
  options `authorities` and `clock`, a `random::generator` and one resolver, which derives
  from `machine_resolver` with `Ports = kept_connections<opener>`. `resolver()` gives a
  handle to it. `.exactly` belongs to each server, not to the options.
- The opener: `plain.connect`, then `tls::over(plain, ...)`; `no_buffer_space` is thrown.
- A wrong setting (address, name, port 53, none or more than three servers, one twice) is
  an `invalid_argument` with an enum of its own, so that it is no `privacy_error`.
- A lookup, in order: what `plain`'s resolver knows here; an address as text, `localhost`
  and `.local` by our own; the clock; the servers. A clock never set fails before the
  resolver, so it is not remembered. The bound is `before_vtr` of tls-connect's
  `secure_block.hpp`, a detail there: mirror it, and say so at our end.
- `searching_resolver` needs a public call for "what is known without a server"; its
  `known_without_servers` is private, and a new hosts file is read in steps before it.
- Passed through where `plain` has them: `authorities`, `wall_clock`, `tell`, `ctrl_c`,
  the secret files and their lock, `neighborhood`, `doorbell_for`, and `start`, `leave`
  and `has_left`. `trouble()` is `net::trouble_of(plain)`: without `no_name_server`, which
  is no trouble here.
- The hook: an optional const member `raise_why_no_names()`, called in `net::connect`
  (`connect_or_stop`) and in ntp-keeper's `ask_or_stop` for `names_silent` and
  `names_failed` alone, after the machine's own trouble. `web::client` rethrows a failure
  of another domain unchanged (`raise_as_web_error`). ntp-keeper is the PC lead's by
  `plan/claims.md`; "off limits: ntp" is read as `libraries/net/ntp`.
- `was_not_private(e)` can be read as "the name leaked"; `no_private_names(e)` cannot.
  A proposal to the lead, not decided.
- The clock from an `ntp::answer`: `net::told_time`, a template over anything whose
  `at(now)` gives a `utc()`, so that `network` does not depend on ntp-keeper.
- To try first: whether `{{.address = ..., .name = ...}}` and a list known only at run
  time can both be taken.

**After it:** the twin with the port-53 counter, the TLS peer, then the documents, record
0284 and the gates (section 10, and the lead's list of statements to update).

**Asked of the connection's reader, answers not seen yet:** the lifetimes of `over()`; a
question that is on two connections or on none; whether there are ever more than two
connections to a server; whether the bounds hold against late answers; whether
`no_resources` and `no_space` are told apart rightly. Settled by the lead: a connection in
use past its certificate's last day stays a hazard in the README, without machinery.

## What changed

1. **The error says why, and is a case.** Its own error domain, `dns::privacy_error`, has
   one value for each reason, and `what()` says both: "names could not be looked up in
   private: the name server's certificate is for another name". `dns::was_not_private(e)`
   asks for the domain, so it is the one case. A network may have a member that throws why
   its names failed; `net::connect` calls it where a lookup failed, and nowhere else. No
   value is added to `net::connect_error`, no byte to `vtr::failure`, and the texts are
   linked only with `over_tls`.
2. So a web server that is silent cannot be reported so: `trouble()` does not say it.
3. **Two connections to a server, never more.** When the resolver repeats a question and
   its connection has said nothing since the question left, the question goes out on a
   second connection too. New questions go to the newest. The old one ends when its
   questions are answered, or 10 s after its last word. No comparison of two clocks.
4. What `plain` answers without a question (its hosts file) is answered from there. Short
   names are not completed.
5. The image program is a device that fetches something. The clock made of an
   `ntp::answer` is a small type of `network` or `over_tls`, not the program's.
6. The expert's loop tells "the stream ended" from "this is no DNS". `to_send` is called
   until it gives nothing. The buffers are `incoming` and `outgoing`.
7. The outer network is `plain` in both places of the first program.
8. EDNS is on in the finished resolvers; its price with a server that ignores such
   questions, 2 s for each new name, stands in the README.
9. Resuming a session and raw public keys are open items; two findings are filed.
10. **hello-web for M7.** Its hosts build `dns::resolver<Sockets, executor, 4>` over their
    stack's sockets, and wrap it (`lease_resolver`, `listed_resolver`,
    `reported_resolver`). The kept connections stand where `Sockets` stands, so such a
    host can take them there and leave its wrappers as they are. What the connections need
    from below is `loop()`, `connect()`, `entropy()`, a clock and authorities, which a
    host has in other shapes: an adapter of some twenty lines, not a `net::network`. So
    the kept connections must not ask for more than those, and `over_tls` is what adds the
    rest. The wrappers call `set_servers` for each new lease; with kept connections the
    servers are fixed, and that call goes away in this mode.

Nothing here has been compiled. Read against the texts of RFC 6891, 7766, 7828, 7830,
7858, 7871 (its option for a client's network), 8310, 8467 and 9210; section 11 has what
they ask for and we leave. Numbers marked "estimate" are not measured.

## The idea in five sentences

1. `dns::over_tls` is a network: it stands on the network that the program has, and
   differs in one thing, whom it asks for names. All that takes a network then asks in
   private, and no call is forgotten.
2. It never asks in plain text. There is no option for it.
3. Each server has one kept connection, an object of its own that no lookup owns.
4. A connection that has said nothing for 10 s is closed, idle or not. What it has not
   answered goes out at once on a new one.
5. Whom to ask next, how long to wait, what to remember and what a "no" is worth stay
   `dns::resolver`'s, and one question for one name stays 0281's.

## 1. Three programs

### Names that nobody on the way reads

```cpp
task<void> private_trains(auto& plain) {
  dns::over_tls net(plain, {{.address = "192.0.2.53", .name = "dns.example"}});
  co_await show_trains(net, "Utrecht");
}
int main() try {
  net::run([](auto& net) { return private_trains(net); });
} catch (const vtr::failure& e) { ... }
```

- `plain`: the network of the system, as `net::run` gives it.
- `dns::over_tls`: a `net::network` over it. `connect`, `listen`, `bind`, `loop` and
  `entropy` are `plain`'s; `resolver()` is its own. Its optional members (`authorities`,
  `wall_clock`, `tell`, `ctrl_c`, the secret files, `neighborhood`) pass through where
  `plain` has them.
- `.address`: where the server is, an IPv4 or IPv6 address as text. `.port` is 853, and 53
  is refused (RFC 7858 3.1: "MUST NOT be port 53").
- `.name`: what its certificate has to say. Up to three servers.
- `show_trains`: the program as it was. It makes a `web::client web(net)`.

Why a network and not only a resolver: `web::client(net)`, `tls::connect(net, host, port)`
and `ntp::ask(net, host)` each call `net.resolver()` by themselves. With a resolver to
pass, whoever forgets it at one call sends that name in plain text, and nothing says so.
Why it wraps and does not derive from the network: a derived one could be passed as
`system_network&`, and would then ask in plain text; so it does not compile. Who wants
the names alone takes `auto names = net.resolver();`, a handle to the shared connection.

Not an argument of `net::run`: there are four forms of `run` (Linux, Windows, a machine, a
test), and the object works in all four as it is. It is one line more.

### A server in an image without an operating system

```cpp
task<void> serve_porch(auto& plain, std::span<const x509::certificate> roots) {
  const auto noon = co_await ntp::ask(plain, "192.0.2.123"); // an address: no name is asked
  told_time clock{noon, plain.loop()};
  dns::over_tls net(plain, {{.address = "192.0.2.53", .name = "dns.example"}},
                    {.authorities = roots, .clock = clock});
  co_await serve(net);
}
int vtr::platform::app_main() noexcept try {
  static pc_board<e1000::e1000e_chip> pc;
  static net::machine machine(pc, {.hostname = "porch"});
  net::run(machine, [](auto& plain) { return serve_porch(plain, our_roots()); });
```

- `ntp::ask(plain, ...)`: the time, asked before there are private names (section 3).
- `told_time`: some five lines of the program, with the `unix_ms()` that `tls::connect`
  wants of a clock.
- `roots`: a machine has no list of authorities, so the program brings one, or
  `.exactly`, the server's one certificate or its fingerprint.
- `machine`: waits for its address as ever. Name servers from DHCP are not asked.

### An expert with a stream

```cpp
std::array<std::byte, 2048> room, packet;
dns::question_stream line(room, dns::carrier::encrypted);     // no I/O, no allocation
dns::stream_question www("www.example.com", dns::type_aaaa);
dns::stream_question mail("mail.example.com", dns::type_a);
line.ask(www);
line.ask(mail);
co_await stream.write(borrow(line.to_send(packet)));          // framed and padded
while (!www.answer() || !mail.answer()) {
  const auto got = co_await stream.read(borrow(line.space()));
  if (!got.status || *got.status == 0 || !line.received(*got.status))
    break;                                                    // ended, or no DNS
}
```

- `question_stream`: RFC 7766's framing and matching on one stream, of whatever kind: IDs,
  lengths, pieces, answers in any order. A length and its message leave in one write.
- `carrier::encrypted`, or `carrier::in_the_clear`: said by the caller, with no default.
  Padding is for the first alone (RFC 7830 6: "MUST NOT use this option if the DNS
  transport is not encrypted"), and the class cannot see what its stream is.
- `stream_question`: one question, the caller's own object, linked into the line while it
  is open. So there is no table and no limit of its own. It leaves when it is destroyed.
- `received`: false when the peer broke the protocol, and the stream is of no more use.
- `answer()`: a `dns::response`, which `dns` has already.

`over_tls` is made of this class through its public header alone.

## 2. When the encrypted server cannot be reached

**Strict is what there is** (RFC 8310's Strict profile): the certificate is checked, and
when no server passes, lookups fail. Nothing else happens.

**The other profile is not offered.** A program that wants names at any price passes
`plain`, and says so by that: the choice is made once, from a setting or from a person's
answer, before the work begins. It is not made in a `catch` around the same work: RFC 8310
5.1 says that a client "MUST NOT fall back from Strict Privacy to Opportunistic Privacy
during the resolution of a given query". The guide says that in a sentence and shows no
such `catch`. The RFC wants Strict from who has Opportunistic (5, SHOULD), and not the
other way round, so leaving it out is no deviation. An option for it would be a second
path through every lookup.

`.exactly` is for a server with a certificate of its own. It accepts that one certificate
and no other. That is not the RFC's pinned profile, which pins the key (RFC 7858 4.2);
section 11.

**What the program sees.** `net::connect_error` gets `names_not_private`: "no private name
server could be reached, and none was asked in plain text". `web::client` and
`tls::connect` get it through `trouble()`, the member by which a network tells its own
trouble today; `no_cable` and `no_address` come before it. `net.why()` is the text of the
last attempt: "its certificate has expired", "nobody answers there"; empty when all is
well. Who calls `resolve` gets `server_failure` or `timed_out` as from any resolver, and
asks `why()`.

## 3. The server's name, its certificate and the time

- **Its own name is never looked up.** The address is required, and a server without one,
  or with the two texts swapped, throws `invalid_argument` when the object is made. The
  name goes to the server in clear (SNI), beside the address that everybody sees anyway.
  RFC 8310 (7.2) would let a strict client ask for the address in plain text, since a
  forged one leads to a server that fails the check. We do not: it would be a question in
  the clear. Who wants it asks `plain` and passes the address on.
- **The check is `tls::over`'s** of `tls-connect`: name, dates, authorities, what the
  system distrusts. The options are its own: `authorities`, `exactly`, `clock`. No list,
  no `exactly`, or no clock at all is thrown when the object is made, not at the first
  lookup.
- **The circle.** A certificate needs the time, and a time server's name needs a lookup.
  - With a clock that was never set (before 2025, `clock_not_set`) a lookup fails at once,
    sends nothing, and is not remembered. So it works from the moment the clock is set.
  - The ways out, best first: a clock with a battery; the time server's *address*, for
    which nobody is asked for a name; the time server's name asked over `plain`, which
    tells the way that one name, in a line one can see.
  - `exactly` does not help: that certificate has dates too.
  - NTP is not authenticated. Who can lie about the time can make an old certificate
    good, if he also has its key. That goes into the hazards.
  - For hello-web: its NTP servers are names. It needs one of the last two ways for its
    first question, and can then ask for the others in private.

## 4. Where it lives, and what it costs

- A new component dns-over-tls in `libraries/net/`: target vtr::dns-over-tls, header
  vtr/dns/over_tls.hpp, namespace `vtr::dns`. Over `dns`, `network` and `tls-connect`.
  The core, vtr/dns/question_stream.hpp, is in `dns`, since it knows no TLS and DNS over
  QUIC frames in the same way.
- Over `tls-connect` and not `tls-stream`: the first owns the buffers, the reasons, the
  wiping and the orderly end already. Written over `tls-stream`, some 300 lines would be
  written a second time. The price is memory (below).
- **`dns` changes in two places, both chosen at compile time:** how a question is built
  (plain, with EDNS, or padded), and that a source of sockets can say "this server is not
  to be had", which `dns::resolver` today waits out as silence. `machine_resolver` takes
  its ports as a parameter: `shared_ports` as now, or the kept connections. They have the
  calls that `shared_ports` has (`ask_as`, `may_receive`, `has_answer`, `rest`).
- **A program without it pays nothing.** `hello_web`: +0 bytes, measured at the first
  build of each change in `dns`.

| what | bytes | |
|---|---|---|
| a kept connection | 59,040, in 64 KiB of pages | `tls-connect`'s README |
| its reading coroutine, idle | under 1 KB | estimate |
| a buffer of 2,048 | only while an answer is coming in | |
| `over_tls` itself | some 3.5 KB, most of it the 8 remembered answers | estimate, from `dns`'s 3,120 |
| a lookup that waits | as today: 512, and 3,928 for each question under way | 0281, an image with Clang |
| after 10 s without a word | the connection and its 64 KiB are gone | |

The first lookup takes three round trips (TCP, TLS 1.3, the question) and later ones one.
A handshake costs some 2 ms of CPU for both ends (`tls_connect_bench`: 1.80 ms).

## 5. The connection

One coroutine of its own for each server: it connects, shakes hands, reads until the end,
and hands each answer to its question. Lookups wait for their question and never read.
0281 lets one lookup read for all, since nobody reads an idle UDP port. An idle connection
has to be read, or its end is not noticed.

- **It begins with the first question for its server**, and goes on when that lookup gives
  up. Otherwise a row of lookups, each with less patience than a handshake takes, would
  never get an answer (the lesson of 0281's review).
- **Several at once, answers in any order.** Each question leaves when it is asked, as one
  TLS record. IDs count up from a random start, so none comes twice on one connection;
  after 65,536 questions a new connection begins. An answer to an ID that was used and is
  no longer open is a late one, and is dropped. One to an ID that was never used, or with
  another question in it, breaks the protocol: the connection ends. An answer without any
  question section is matched by its ID alone (RFC 7766 7 allows it).
- **When it ends**, whoever ended it, what is not answered goes out at once on a new one:
  RFC 7766 6.2.4, "SHOULD retry unanswered queries". Two connections in a row that end
  without a single answer fail their questions, and the resolver asks the next server. So
  a server that closes just as a question leaves costs a handshake, one that serves a
  hundred questions for each connection works, and one that always hangs up ends at the
  second. It is one bit for each server. The old connection is closed before the new one
  opens: one at a time (6.2.2).
- **Silent for 10 s: closed**, whether something is asked or not. That is the idle time
  (RFC 7766 6.2.3: a client "MUST take care to minimise" it; RFC 7858 3.4: not closed at
  once after an answer, and no number), the bound for a dead connection, and the end of
  the wait after a sleep: both the loop's clock and the time of day are looked at, since
  the first stands still while a computer sleeps, and there is always a clock here.
- **A server that could not be had is left alone** for 1 s, then twice as long each time,
  to 30 s: the numbers by which a failed name is remembered. Lookups meanwhile fail at
  once with the same reason. An answer or `flush()` ends it. A certificate that has
  expired so costs some 120 handshakes an hour, and not one for each name.
- **One slow name holds up nobody**, with a server that answers out of order. One that
  answers strictly in turn makes the others wait behind it; with a second server they go
  there after 2 s. That is said in the README and not cured.
- **Padding:** each question to the next multiple of 128 bytes (RFC 8467 4.1), counted
  without the two bytes of its length, with option 12 as the last one, of zeros. The
  server then MUST pad its answer, to 468 or a multiple. A padded answer may not be longer
  than the size that our OPT record names (RFC 7830 4), so over TLS that says 2,048, the
  buffer, and not 1,232.
- **"Tell nobody my network":** the option of RFC 7871 with a prefix length of 0, which
  RFC 8310 11.1 asks of a client (SHOULD). Without it a resolver may tell the servers it
  asks which network the question came from. Eight bytes, taken from the padding.
- **No fallback without OPT here**, whatever the server says: RFC 6891 6.2.2, "if [...]
  any future option using EDNS is required, no fallback should be performed".
- Quiet timers (`exec::quiet_timer`) for the 10 s and for the handshake's limit: an idle
  connection does not keep `net::run` from returning.

**With 0281:** one question for one name and type stays, and saves the server work. Ports,
their youth and the pace fall away and are not linked: a forger on the way has no part in
a TLS connection, and TCP has its own flow control. A thousand names are a thousand
records on one connection and one socket of the stack's.

## 6. EDNS(0) over UDP

- **For whom:** the finished forms (`system_resolver`, `net::resolver`), without being
  asked. A `dns::resolver` of one's own has it by a template argument, and is else
  byte for byte what it was.
- **1,232 bytes:** the largest datagram that crosses every IPv6 link whole (1,280 less 40
  and 8), and what DNS flag day 2020 asks for. More would arrive in fragments, which get
  lost and can be forged. Never more than the buffer that waits for it. RFC 6891 6.2.5
  (SHOULD) would begin with some 4,096 and go down to 1,280 to 1,410; 6.2.3 (SHOULD NOT)
  refuses a size that causes fragments where they are blocked, which nobody can know. So
  we begin with its second step.
- **A server that chokes on it. One rule: the OPT record goes with the first question to a
  server, never with its repetition.** FORMERR without an OPT record in it, which is how a
  server without EDNS has to answer (RFC 6891 7), or NOTIMP: repeated at once, without. A
  FORMERR that has one comes from a server that knows EDNS and dislikes the question: a
  failure, as today. Silence: repeated after 2 s, as today, without. The repetition has
  the same ID and port, so an answer to either counts, one with an OPT record too. Nothing
  is remembered about a server (a MAY). The RFC allows all of it: the record is a MAY in
  every request (6.1.1), and "a requestor [that] detects that the remote end does not
  support EDNS(0) [...] MAY issue queries without" (6.2.2). Silence proves nothing of the
  kind, and does not have to. A FORMERR of a bare header, without the question, is not
  believed over UDP (RFC 5452) and counts as silence. Such a server costs a round trip or
  2 s for each new name; since 2019 the large resolvers do not work around silence at all.
  The other price: when a packet was simply lost, a long answer to the repetition comes
  cut short and is fetched over TCP, as every one is today.
- **The upper half of the error code** in the answer's OPT is read: BADVERS would
  otherwise look like "no address of this kind". Two OPT records are no answer.
- **Cookies (RFC 7873): no.** They help against who has to guess, which stands at one in
  1.85 billion for a question. They want 40 bytes kept for each server, and an answer
  without a cookie has to be believed all the same, as many servers know none. Who wants
  more than guessing-proof names has TLS now.
- **Keepalive (RFC 7828): no.** It is a MAY there, and a SHOULD in RFC 9210's advice to
  operators. It asks a server to wait longer and tells us how long it does. We hold a
  connection for 10 s only, and a question that meets a closing one goes out again. A
  server may send the option unasked; it is ignored, as every unknown one MUST be.

## 7. What the peer may do

| the peer | we |
|---|---|
| has a certificate that is expired, for another name, from nobody known | no lookup is answered by it; the next server, else `names_not_private`; `why()` says which |
| speaks TLS 1.2 only, or no TLS | the same: "no common version", "not TLS" |
| takes the connection and says nothing | the handshake ends after 10 s; the next server is asked after 2 s |
| answers in another order, late, or in pieces of one byte | right |
| answers a question that was given up | dropped |
| answers what was never asked, or an ID with another question | the connection ends |
| sends a length under 12 | the connection ends |
| sends an answer over 2,048 bytes | that question fails; the rest is skipped, and the connection goes on |
| sets TC, though TCP has no need of it | a failure of that question |
| says SERVFAIL or REFUSED | the next server, as today |
| closes after each answer, or after a hundred | works, at a handshake each |
| closes before any answer | once more at once; then a failure, and it is left alone for 1 s, 2 s, to 30 s |
| answers without the question in it | matched by the ID |
| pads its answer badly, or not at all | believed; the names are as safe as its padding |
| closes while nothing is asked | noticed at once; its memory goes back |
| does not read what we send | our writes wait; silent for 10 s: closed |
| talks without an end while nothing is asked | the first message ends the connection, unless it is a late answer |
| lies about an address | believed. TLS says who answers and not that it is so |

## 8. How a lookup can stand still

| what is silent | for how long | what says so |
|---|---|---|
| the machine has no address yet | its `patience`, as every connect | `no_address`, `no_cable` |
| the TCP connect, or the handshake, one server | 10 s | `timed_out`; `why()`: nobody answers |
| the same, with another server | 2 s, and nothing for the next names while it is known as silent | |
| the connection died without a word (another network, a router started anew) | until 10 s after its last word, then a handshake; a lookup begun just after that word ends `timed_out` | with UDP it is 2 s: this is the price of not taking a slow server for a dead one |
| the computer slept for more than 10 s | a handshake | |
| the server is slow with this name | 10 s | `timed_out` |
| a server that answers in turn is slow with the name before | 10 s, or 2 s with a second server | `timed_out` |
| the server could not be had a moment ago | not at all, for 1 to 30 s | the same reason again |
| the clock was never set | not at all | `why()`: the clock is not set |
| the name failed before | not at all, for 1 to 30 s (RFC 9520) | `from_cache` |

`within`, or a lookup's own limit, ends each of them sooner. `flush()` closes the
connections as well.

## 9. Left out

- **DNS over HTTPS:** another carrier for the same questions, with ID 0 and no framing. It
  needs the calls of the kept connections, over HTTP/2.
- **DNS over QUIC:** a stream for each question: `question_stream`'s framing, with ID 0.
- **hello-web and its dashboard:** `over_tls` around its network, `why()` and the servers
  as the lines to show, and an answer to the circle of section 3.
- **DNSSEC:** the DO bit in the OPT record, answers larger than 2,048, and a validator.
- **Discovery (RFC 9462):** a lookup over `plain` that ends in a `tls_server`; a server
  that is given at run time, for which `over_tls` is made anew.
- **A server role:** the framing serves both ends; the rest is another library.
- The hosts file and short names on Linux: `over_tls` answers `localhost`, addresses,
  `.local`, `.invalid` and `.onion` as `net::resolver` does. A name that is only in
  `/etc/hosts` is asked of the server.

## 10. How it is tested

- **The core against a slow and plain model** in its first commit: random questions,
  answers in random order and random pieces, some late, some wrong. The model has the
  whole stream in one buffer and searches it. Leaving out nothing is the aim; what is left
  out is listed at its top.
- **The kept connection against the same lookups over UDP on a perfect network:** nobody
  may fail here who was answered there, with servers that close after n answers, take 7 s,
  or die at a random moment, two servers, and lookups with little patience.
- **Fuzz target** dns_question_stream_fuzz for the stream; `dns_message_fuzz` gets the OPT
  record.
- **The twin:** `made_up_network` with a server that speaks TLS, pieces, cuts, silence, a
  sleep, a clock that is not set; and the native stack over links that lose packets.
- **Real peers, on this machine alone:** dnsmasq in a network namespace for EDNS over UDP,
  and a forwarder of Python's `ssl` (OpenSSL 3.0.13) before it for TLS, over loopback.
- **That nothing is asked in plain text** has a test of its own: in every failing case the
  made-up network counts what went to port 53, and must count none. It is tried with a
  planted leak.

## 11. What the RFCs ask for, and we do not have

With the first two open, RFC 8310 is `partial` in its matrix and the README says so: these
are MUSTs, whatever else is finished.

| where | level | what | |
|---|---|---|---|
| RFC 8310 9 | MUST implement | resuming a TLS session without state at the server | `tls`' client can; `tls-connect` never asks for a ticket. An open item: it saves the certificates' check at each new connection, and needs a place for the ticket, which is a secret |
| RFC 8310 9 | MUST implement | raw public keys (RFC 7250) | not in `tls`: a finding for the Linux lead. A client may only offer them with a pinned key |
| RFC 7858 4.2 | MUST, of the pinned profile | pins of a key's SHA-256, in base64 | we do not have that profile. `.exactly` pins the whole certificate, so a renewed one with the same key is refused |
| RFC 8310 8.1 | MUST | the whole certification path is checked | met without `.exactly`; with it, one certificate is compared instead |
| RFC 7858 3.1 | SHOULD | leave a server that failed alone, "such as one hour" | 30 s at most: a strict client with one server would have no names for an hour because a router started anew. 8 (2) there: "wait and retry later, depending on their privacy profile" |
| RFC 8310 11, 8.2 | SHOULD | DANE | needs DNSSEC |
| RFC 6891 6.2.5 | SHOULD | begin with 4,096 bytes | section 6 |
| RFC 9210 (BCP) | SHOULD | keepalive option | section 6 |
