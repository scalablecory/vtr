# Scratch: DNS over TLS and EDNS(0)

Phase 11d's first half, decision 0284. Step 1 is this design, before any code; step 2 the
core, the driver and the composed call. Removed before the report.

- [ ] Step 1: the design, sent to the lead.
- [ ] Step 2: compliance rows, the sans-I/O core with its fuzz target, the driver, the
      finished form, the twin, a real peer, a reader, mutants, the gate.

Nothing here has been compiled. What the RFCs say is from memory, since no copy of them is
in the tree. Before a compliance row is written, its sentence is read in the RFC's text.
Numbers marked "estimate" are not measured.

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
- `.address`: where the server is, an IPv4 or IPv6 address as text. `.port` is 853.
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
dns::question_stream line(room);                              // no I/O, no allocation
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
  lengths, pieces, answers in any order.
- `stream_question`: one question, the caller's own object, linked into the line while it
  is open. So there is no table and no limit of its own. It leaves when it is destroyed.
- `received`: false when the peer broke the protocol, and the stream is of no more use.
- `answer()`: a `dns::response`, which `dns` has already.

`over_tls` is made of this class through its public header alone.

## 2. When the encrypted server cannot be reached

**Strict is what there is** (RFC 8310's Strict profile): the certificate is checked, and
when no server passes, lookups fail. Nothing else happens.

**The other profile is a line of the program.** Who wants plain text rather than nothing
has `plain` in hand:

```cpp
try {
  co_await show_trains(net, "Utrecht");
} catch (const failure& e) {
  if (e.code() ... net::connect_error::names_not_private) // the program's decision
    co_await show_trains(plain, "Utrecht");
}
```

It stands in the source, where a reader finds it. A flag would be a second path through
every lookup, and would need a memory of which server to try again when. Encrypting
without checking who answers is left out too: for a server with a certificate of its own
there is `.exactly`.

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
  another question in it, breaks the protocol: the connection ends.
- **When it ends**, whoever ended it, what is not answered goes out at once on a new one:
  as long as the old one had answered something. A connection that ended without a single
  answer fails its questions, and the resolver asks the next server. So a server that
  closes just as a question leaves costs a handshake, one that serves a hundred questions
  for each connection works, and one that always hangs up ends at the second.
- **Silent for 10 s: closed**, whether something is asked or not. That is the idle time
  (RFC 7766 wants it short), the bound for a dead connection, and the end of the wait
  after a sleep: both the loop's clock and the time of day are looked at, since the first
  stands still while a computer sleeps, and there is always a clock here.
- **At most one attempt a second** to a server that could not be had. Lookups in that
  second fail at once with the same reason. A certificate that has expired so costs one
  handshake a second, and not one for each name.
- **One slow name holds up nobody**, with a server that answers out of order. One that
  answers strictly in turn makes the others wait behind it; with a second server they go
  there after 2 s. That is said in the README and not cured.
- **Padding:** each question to the next multiple of 128 bytes (RFC 8467), with option 12.
  The server pads its answers because we did.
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
  lost and can be forged. Never more than the buffer that waits for it.
- **A server that chokes on it. One rule: the OPT record goes with the first question to a
  server, never with its repetition.** FORMERR or NOTIMP to a question with OPT: repeated
  at once, without. Silence: repeated after 2 s, as today, without. The repetition has the
  same ID and port, so an answer to either counts. Nothing is remembered about a server.
  Such a server costs a round trip or 2 s for each new name; since 2019 the large
  resolvers do not work around silence at all. The other price: when a packet was simply
  lost, a long answer to the repetition comes cut short and is fetched over TCP, as every
  one is today.
- **The upper half of the error code** in the answer's OPT is read: BADVERS would
  otherwise look like "no address of this kind". Two OPT records are no answer.
- **Cookies (RFC 7873): no.** They help against who has to guess, which stands at one in
  1.85 billion for a question. They want 40 bytes kept for each server, and an answer
  without a cookie has to be believed all the same, as many servers know none. Who wants
  more than guessing-proof names has TLS now.
- **Keepalive (RFC 7828): no.** It would tell us when the server means to close. We need
  not know: a question that meets a closing connection goes out again.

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
| closes before any answer | failure; again in a second at the earliest |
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
| the server failed less than a second ago | not at all | the same reason again |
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
- Resuming a TLS session (`tls-connect` has none), the hosts file and short names on
  Linux: `over_tls` answers `localhost`, addresses, `.local`, `.invalid` and `.onion` as
  `net::resolver` does. A name that is only in `/etc/hosts` is asked of the server.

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
