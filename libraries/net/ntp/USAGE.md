# ntp: know the time, keep a clock right, serve it

A machine's clock drifts: a cheap crystal gains or loses a second or two a day, and a
board without a battery starts at whatever time it was built with. NTP asks servers that
know the time, and from their answers works out how far off this clock is. This library is
a client that asks once, a full client that keeps a clock right from several servers and
sees through one that lies, and a server that answers a network without letting one
machine flood it. It runs on `vtr`'s loop, over the sockets you give it: Linux's, or the
in-tree stack on a board with no operating system.

**It never sets the system clock.** It tells your program how far off its clock is, or
steers a clock that your program reads. On Linux, chronyd or systemd-timesyncd already
keeps the system clock right, and `chronyd -Q 'server ADDRESS iburst'` measures one server
in a line ("System clock wrong by 1.250041 seconds", in 0.2 s against a server on this
machine 1.25 s ahead, the first of the test below). Use them for the machine. Take this
library for a program that has no operating system under it, that keeps its own clock
without root, or that must say why a server gave no time: chronyd said "No suitable source
for synchronisation" for a refusal, a server that does not know the time and one that is
not there, after 8 to 10 s each. This library tells the three apart, the first two at
once; silence takes it 15 s, three tries of 5.

## A first program

`ntp_first` asks one server once and says how far off this machine's clock is:

<!-- example: examples/ntp_first.cpp -->
```cpp
// How far off is this machine's clock? Asks the time server at the address on the command line,
// once, and says. It sets no clock.
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vtr/exec/event_loop.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>

namespace io = vtr::io;
namespace ntp = vtr::ntp;

const ntp::leap_table leaps = ntp::leap_table::builtin();

// This machine's clock, in the TAI time that ntp counts in: UTC, and the leap seconds before it.
struct system_clock {
  ntp::instant tai_now() const {
    std::timespec now{};
    std::timespec_get(&now, TIME_UTC);
    const auto tai = leaps.to_tai({now.tv_sec, 0, false});
    return tai ? *tai + ntp::duration::nanoseconds(now.tv_nsec) : ntp::instant{};
  }
};

const char* in_words(ntp::query_error why) {
  switch (why) {
  case ntp::query_error::timeout:
    return "no answer";
  case ntp::query_error::kiss_deny:
  case ntp::query_error::kiss_restrict:
    return "the server refuses to serve this machine: ask another one";
  case ntp::query_error::kiss_rate:
    return "the server asks to be asked less often";
  case ntp::query_error::kiss_other:
    return "the server sent a code instead of the time";
  case ntp::query_error::unsynchronized:
    return "the server does not know the time itself";
  case ntp::query_error::no_time:
    return "this machine's clock is before 1972";
  case ntp::query_error::no_buffer:
    return "no memory for a packet";
  case ntp::query_error::io:
    return "the network refused to send";
  case ntp::query_error::canceled:
    return "canceled";
  case ntp::query_error::invalid_config:
    return "the configuration is not valid";
  }
  return "?";
}

// `status` becomes 0 once the server has said what time it is.
vtr::task<void> ask(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint server,
                    vtr::random::key secret, int& status) {
  auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::any(), 0});
  if (!socket) {
    std::puts("no socket");
    co_return;
  }
  system_clock clock;
  vtr::paged_buffer_pool<> buffers{2048};
  const ntp::client_config config{.seed = secret};
  ntp::client_stats stats;
  ntp::client client(*socket, loop, clock, leaps, buffers, config, stats);

  const auto found = co_await client.query(server);
  if (!found) {
    std::printf("%s\n", in_words(found.error()));
    co_return;
  }
  const double offset = found->offset.seconds_double(); // add it to this clock to match
  std::printf("this clock is %.2f s %s the server's\n", offset < 0 ? -offset : offset,
              offset < 0 ? "ahead of" : "behind");
  std::printf("the answer took %.1f ms to come back; the server is %u step%s from a reference\n",
              found->delay.seconds_double() * 1e3, static_cast<unsigned>(found->stratum),
              found->stratum == 1 ? "" : "s");
  status = 0;
}

int main(int argc, char** argv) {
  const auto address = argc > 1 ? io::parse_ipv4(argv[1]) : std::nullopt;
  if (!address) {
    std::puts("usage: ntp_first ADDRESS");
    return 2;
  }
  vtr::uring::ring ring;
  vtr::random::getrandom_source entropy;
  vtr::random::key secret{0, 0};
  if (!ring.init() || !vtr::random::make_key(entropy, secret)) {
    std::puts("no io_uring, or no random numbers");
    return 1;
  }
  vtr::uring::monotonic_clock monotonic;
  vtr::exec::executor loop{vtr::time::clock_ref(monotonic)};
  int status = 1;
  vtr::exec::run(loop, ask(ring, loop, {*address, ntp::port}, secret, status), ring);
  return status;
}
```

Its test runs it against three small servers on this machine (`time_servers.py`, in a
network of its own): one 1.25 s ahead, one that refuses everybody, one that does not know
the time, and an address where nobody answers:

<!-- output: examples/ntp_first.out -->
```text
$ ntp_first 127.0.0.1
this clock is 1.25 s behind the server's
the answer took ... ms to come back; the server is 1 step from a reference
$ ntp_first 127.0.0.2
the server refuses to serve this machine: ask another one
$ ntp_first 127.0.0.3
the server does not know the time itself
$ ntp_first 127.0.0.4
no answer
$ ntp_first time.example.com
usage: ntp_first ADDRESS
```

What to notice:

- **Time is TAI, and the clock is yours.** `client` reads the time through any object with
  `tai_now()`, and the `leap_table` turns it into the UTC that the server sends. Here that
  is the system clock; on a board it is a counter. `leap_table::builtin()` knows the leap
  seconds up to its release, and a stale table is a second off after the next one.
- **The seed is a secret.** The request carries a random number that the answer has to
  repeat, so that a forged or late answer is not taken. `client_config::seed` has no
  default: a program that forgets it does not compile. One client may ask any number of
  servers, one after another; two clients with one seed take each other's answers.
- **An error is a value.** `query` returns the sample, or a `query_error` that says why:
  a server refuses (a "kiss" with DENY or RSTR), and the program must not ask it again;
  it does not know the time, and is not believed; or no answer came in three tries of
  five seconds (`client_config::timeout` and `attempts`). `query` remembers nothing
  between calls: not asking a refusing server again is the program's to do.
- **The offset is what to add to this clock** to match the server's: positive when this
  clock is behind.

What it costs: the coroutine frames are all it allocates, from the default pool or from an
allocator that is the constructor's last argument; `client.run`, below, takes one block
for all its queries. A query holds a buffer of your pool for its request until it is sent,
and one for each answer it reads. With GCC 14 in this repository's debug build
(`tools/frames/frames.py list`), a query's frame is 1016 bytes and its receive's 840.
Clang 20, optimizing, puts both into the caller's frame: `ask` is one frame of 1488 bytes.
The full client's object holds eight servers' filters, and in `keep_time` it lives in the
frame: 7376 bytes with GCC, 7112 with Clang.

Link `vtr::ntp`; the program also links `vtr::uring`, `vtr::executor`, `vtr::pools` and
`vtr::random-linux`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep a clock right

A program that runs for days asks again and again, and should not believe one server: a
server can be wrong by seconds and still answer promptly. The full client polls up to
eight servers on one socket, keeps the best of each one's last eight answers, finds the
servers that agree and leaves out the one that does not, and steers a clock: a step at the
start (up to three), then small changes of its rate. Later it steps only for an offset of
more than 128 ms that lasts 15 minutes, and never for one of more than 1000 s.

Here the clock starts 2.5 s behind, its crystal runs 30 parts per million fast (2.6 s a
day), and of four servers one is 3 s ahead. It all happens in a simulated office
(`office.hpp`, below), where an hour takes a few milliseconds and the true time is known:

<!-- example: examples/ntp_keep.cpp#clock -->
```cpp
// The clock that the program reads: the machine's own, which runs freely, steered by what the
// NTP client decides. Only the steering changes; the machine's clock is never set.
template <class Raw>
struct disciplined_clock {
  Raw raw;
  ntp::steered_clock steer{raw.tai_now()};
  ntp::instant tai_now() const { return steer.at(raw.tai_now()); }
};

// Called by the client with each decision: a step at the start, then small changes of rate.
template <class Clock>
void adjust(void* context, const ntp::adjustment& change) noexcept {
  auto& clock = *static_cast<Clock*>(context);
  clock.steer.apply(change, clock.raw.tai_now());
  if (change.what == ntp::adjustment::kind::stepped)
    std::printf("stepped by %+.3f s\n", change.step);
}

// Polls `servers` and steers `clock` until `stop`. The same code runs on io_uring sockets: give
// it a vtr::uring::legacy::udp_socket and a vtr::exec::executor.
template <class Socket, class Timers, class Clock>
vtr::task<void> keep_time(Socket& socket, Timers& timers, Clock& clock,
                          std::span<const io::ipv4_endpoint> servers, vtr::random::key secret,
                          io::cancel_token stop) {
  vtr::paged_buffer_pool<> buffers{2048};
  ntp::full_client_stats stats;
  ntp::full_client<Socket, Timers, Clock> client(socket, timers, clock, leaps, buffers,
                                                 {.seed = secret}, stats);
  for (const auto& server : servers)
    if (!client.add_server(server)) {
      std::puts("more than eight servers, or the config is not valid");
      co_return;
    }
  (void)co_await client.run(&adjust<Clock>, &clock, stop); // it ends only when stopped

  const auto now = client.snapshot();
  std::printf("the rate is corrected by %+.1f ppm\n", now.system.frequency * 1e6);
  for (std::size_t i = 0; i < now.sources.size(); ++i) {
    if (now.sources[i].state == ntp::source_state::unused)
      continue;
    char text[io::ipv4_endpoint::text_max];
    const auto length = static_cast<int>(io::format(now.servers[i].address(), text));
    std::printf("%.*s is %s\n", length, text, ntp::name(now.sources[i].state));
  }
}
```

<!-- output: examples/ntp_keep.out -->
```text
stepped by +2.500 s
after 10 minutes: +0.000033 s from the true time
after 20 minutes: +0.000183 s from the true time
after 30 minutes: +0.000134 s from the true time
after 40 minutes: +0.000054 s from the true time
after 50 minutes: +0.000056 s from the true time
after 60 minutes: -0.000003 s from the true time
the rate is corrected by -30.2 ppm
10.0.0.2 is selected
10.0.0.3 is combined
10.0.0.4 is combined
10.0.0.5 is falseticker
```

- **The machine's clock is never touched.** `steered_clock` maps the free-running clock to
  the steered one; `adjust` hands it each decision. Read the time through
  `disciplined_clock::tai_now()`. The raw clock must be one that nothing else steers: on
  Linux a monotonic counter with an epoch you fix at start, not the system clock that
  chronyd keeps (each of its steps would jump yours); on a board, a counter.
- **The liar is found.** 10.0.0.5 is a `falseticker`: its answers fall outside the range
  where the others agree, and it does not steer the clock. Of two servers that disagree,
  neither can be outvoted, so give it four.
- **It takes a while.** The first step comes after a burst of four requests, 2 s apart,
  when the network is up; add the servers once the board has an address, or the first
  step can wait a whole poll (64 s). A clock before 1972 has no UTC to send: the full
  client then sends nothing, and says nothing, so set it roughly first.
  The rate is learnt over minutes; the error here is under 0.2 ms from the tenth minute
  on, on a network whose packets take 2 to 3 ms and lose one in twenty.
- **The poll grows from 64 s to 1024 s** as the clock settles (`engine_config::min_poll`
  and `max_poll`, in powers of two). A server is asked at most eight times in 64 s.

`client.snapshot()` gives every number that `chronyc tracking` and `chronyc sources` show,
as values, and `client.run(on_adjust, on_event, context, stop)` reports each change of a
server's state and each kiss as it happens. `ntp::pool` takes the servers from a name, as
`pool.ntp.org`, and replaces one that stops answering; `dns` resolves the name
(`dns::named_pool`).

## Serve the time to your network

A gateway, or a board with a GPS receiver, answers the machines around it. `ntp::server`
answers every client in its own version, says what its clock says of itself
(`server_status`: synchronized, stratum, reference), and limits each client to one answer
every 2 s on average, with bursts of 8. A client over its limit gets a request to slow
down (a RATE kiss) at most once in 10 s and silence otherwise. An answer is never larger
than its request, so the server is no use to somebody who would flood a third machine
through it. The server of the office:

<!-- example: examples/office.hpp -->
```cpp
// An office for the examples that need no real network: hosts on a simulated Ethernet, where an
// hour takes a moment and the true time is known. Host 10.0.0.N is `office::add_host(N)`.
#pragma once

#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using office = vtr::net::testing::sim_network;

inline const vtr::ntp::leap_table leaps = vtr::ntp::leap_table::builtin();

// The simulation's clock, as TAI: a fixed midnight, plus the simulated seconds; `error`
// ahead of that at the start and `rate` faster (30e-6: 30 parts per million).
struct office_clock {
  const vtr::exec::executor* loop;
  vtr::ntp::duration error{};
  double rate = 0.0;
  vtr::ntp::instant tai_now() const {
    const auto midnight =
        *leaps.to_tai({vtr::timebase::days_from_civil(2026, 12, 24) * 86400, 0, false});
    const std::int64_t elapsed_ns = loop->now().ns;
    const auto gained = static_cast<std::int64_t>(rate * static_cast<double>(elapsed_ns));
    return midnight + error + vtr::ntp::duration::nanoseconds(elapsed_ns + gained);
  }
  // What a server on this clock says of it: synchronized to a GPS receiver.
  vtr::ntp::server_status status() const {
    return {.synchronized = true, .stratum = 1, .reference_id = vtr::ntp::code("GPS\0")};
  }
};

// A time server on host 10.0.0.`host`, `error` off the true time, until `stop`; what it did goes
// to `stats`.
inline vtr::task<void> time_server(office& net, std::uint8_t host, vtr::ntp::duration error,
                                   vtr::ntp::server_stats& stats, vtr::io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(net.add_host(host).net, vtr::ntp::port);
  if (!socket)
    co_return;
  office_clock clock{&net.ex, error};
  vtr::paged_buffer_pool<> buffers{2048};
  // A test may take any seed; a real server takes it from vtr::random::make_key. The server
  // keeps a pointer to the config, so it is a variable, not a temporary.
  const vtr::ntp::server_config config{.seed = vtr::random::key{host, 7}};
  vtr::ntp::server server(*socket, net.ex, clock, leaps, buffers, config, stats);
  co_await server.run(stop);
}
```

Ten minutes in which a laptop asks every 64 s, as a client should (`client.run`), and a
broken gadget asks twice a second:

<!-- example: examples/ntp_serve.cpp#laptop -->
```cpp
// Asks the server every poll interval (64 s unless the config says otherwise), until `stop` or a
// refusal; each answer goes to `heard`.
vtr::task<void> laptop(office& net, laptop_log& log, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(net.add_host(10).net, 0);
  if (!socket)
    co_return;
  office_clock clock{&net.ex, ntp::duration::ratio(-3, 4)};
  vtr::paged_buffer_pool<> buffers{2048};
  const ntp::client_config config{.seed = vtr::random::key{10, 1}};
  ntp::client_stats stats;
  ntp::client client(*socket, net.ex, clock, leaps, buffers, config, stats);
  const ntp::query_error ended = co_await client.run({addr(2), ntp::port}, &heard, &log, stop);
  std::printf("laptop: %u answers, %llu questions, the last offset %+.3f s, ended: %s\n",
              log.samples, static_cast<unsigned long long>(stats.sent), log.last_offset,
              ended == ntp::query_error::canceled ? "stopped" : "refused");
}
```

<!-- output: examples/ntp_serve.out -->
```text
laptop: 10 answers, 10 questions, the last offset +0.750 s, ended: stopped
gadget: 307 answers, 60 requests to slow down, 832 left unanswered
server: 1210 requests, 317 answers, 60 requests to slow down, 833 dropped
```

The laptop got every answer, and the gadget one in four. The server's clock is any object
with `tai_now()` and `status()`. A server whose own time comes from the full client
reports `client.status()` there, so that its clients see its stratum and whether it is
synchronized. The rate table has 64 slots (the fourth template argument); a client whose
slot another takes starts afresh (`server_stats::evictions`).

## When it goes wrong

`query` returns a `query_error`:

| You see | Because | Do |
|---|---|---|
| `timeout` | no acceptable answer in `attempts` tries of `timeout` each | another server |
| `kiss_deny`, `kiss_restrict` | the server refuses this client | never ask it again |
| `kiss_rate` | asked too often | ask less often |
| `kiss_other` | the server sent another code instead of the time | another server, or later |
| `unsynchronized` | the server does not know the time itself | another server |
| `no_time` | this clock is before 1972: there is no UTC to send | set it roughly first (a build date, a battery clock) |
| `no_buffer`, `io` | the pool was empty, or the socket failed, in at least one try, and no try got an answer | each try waits out its time, so this is not a spin |
| `invalid_config` | `client_config::valid()` is false | nothing was sent |

**`client.run` ends only on DENY, RSTR, the stop token or an invalid config.** Every other
error is a poll that gave no sample: it calls nothing, and polls again, twice as late
after a timeout or another kiss (up to `max_poll_interval`, 36 hours unless you set less:
after a long outage the next try can be hours away) and for good after RATE. Watch
`client_stats` (`timeouts`, `unsynchronized`) to change servers, or call `query` yourself.
The full client's `run` ends only when stopped; its snapshot says what each server is.

Answers that are not for this request (from another address, with the wrong number) are
counted in `client_stats::ignored` and waited past, not taken. An answer stamped in an
inserted leap second is dropped and asked again.

**Keep alive what `client` and `server` were given while they run**: the socket, the
timers, the clock, the leap table, the pool, the config, the stats and a frame allocator
of your own. They keep pointers. A config passed as a temporary (`{.seed = ...}` in the
call) compiles and is then read dead: a server may drop every request, a client may
refuse or wait without end. That is why `office.hpp` names it. `full_client` and `pool`
copy their config, so `{.seed = secret}` is safe in `keep_time`, and only there.

## Testing your program

Write the code that uses NTP over a socket type of its own, as `keep_time` is, and test it
in the simulated office: `vtr::net::testing::sim_network` gives hosts on a simulated
Ethernet (`add_host(N)` is 10.0.0.N) with a link of your choice (latency, jitter, loss),
and runs the program, the servers and the stack together. Three things change: the socket
(`vtr::net::legacy::udp_bind(host.net, 0)` instead of `vtr::uring::legacy::bind(ring,
{io::ipv4_address::any(), 0})`), the timers (the network's executor, `net.ex`) and the
clock (one that reads `net.ex.now()`, as `office_clock` does). Then time is a number, so a
day of polls takes a moment and a seed gives the same run each time. Link
`vtr::simulation` and `vtr::netstack`.

For the decisions alone, without sockets: `ntp::judge_reply` takes an answer and says what
it means, and `ntp::responder` answers a request in a buffer (`examples/ntp_example.cpp`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The protocol is ready for work: it has met chronyd and ntpsec, it keeps a clock within a
fraction of a millisecond in its twin, and it refuses what a forger or a flood sends. What
gets in the way is around it: a clock in TAI that every program writes, texts for the
errors, a name for a server, and objects that must outlive it without a word.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `struct system_clock {` breaks 1: every program on Linux writes the same twelve lines to
  read the system clock as TAI. Wanted: `vtr::ntp::system_clock clock;`.
- `const char* in_words(ntp::query_error why) {` breaks 2: the errors have no texts.
  Wanted: `ntp::describe(found.error())`.
- `std::puts("usage: ntp_first ADDRESS");` breaks 3: a server is an address; a name such
  as `pool.ntp.org` needs a `dns::resolver`, a `dns::named_endpoint` and `run_named`, or
  `ntp::pool` with the full client. Wanted: `client.query("pool.ntp.org")` with a resolver
  given once.
- `auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::any(), 0});` breaks 1:
  the socket comes from a namespace called `legacy`. Wanted:
  `vtr::uring::udp_socket::bind(ring, {})`.
- `const vtr::ntp::server_config config{.seed = vtr::random::key{host, 7}};` breaks 5:
  the server and the client keep a pointer to their config, and a temporary in the call
  compiles and then silently drops every request. Wanted: the config taken by value, as
  the full client does.
- `vtr::exec::run(loop, ask(ring, loop, {*address, ntp::port}, secret, status), ring);`
  breaks 1: a program's result comes back through a reference. Wanted:
  `return vtr::exec::run(loop, ask(...), ring);` with a `task<int>`.
- `clock.steer.apply(change, clock.raw.tai_now());` breaks 1: a steered clock is put
  together from three parts (the raw clock, `steered_clock`, a callback that applies).
  Wanted: `ntp::disciplined_clock<Raw>`, which `full_client` steers itself.
- `ntp::duration::ratio(-5, 2)` breaks 2: a duration of 2.5 s is a ratio, and
  `from_seconds(double)` lives in `filter.hpp`, which SNTP programs do not include.
  Wanted: `ntp::duration::seconds(2.5)`.
- `const ntp::query_error ended = co_await client.run({addr(2), ntp::port}, &heard, &log, stop);`
  breaks 2: `run` says nothing of a server that stops answering or stops knowing the
  time; it only polls later. Wanted: a callback for each poll that gave no sample, with
  its `query_error`.
- "A full client whose clock is before 1972 sends nothing" breaks 2: it counts nothing
  either, so it looks like a quiet network. Wanted: a count and an event, as the SNTP
  client's `query_error::no_time`.
- "A long outage makes the next poll late" breaks 4: after a day without answers, `run`
  waits about a day before it asks again. Wanted: a default that recovers within the hour.
