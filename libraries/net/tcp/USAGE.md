# tcp: a connection without a socket

A device with a network port and no operating system wants to show a web page. A test wants
to know what a slow line does to a download, today, on this desk, and the same again
tomorrow. In both there is no socket, and what has to happen in its place is TCP: number
each byte, send again what got lost, slow down before the line is full, and notice when
the other end is gone.

This library is that and nothing else. A connection is an object. You give it the segments
that arrive and the time, and it gives you the segments to send. It never reads a clock,
never waits and never allocates, so the same object works in a device and in a test that
goes through a day in a moment.

If your program runs on an operating system, use its sockets. If it does not and you want
sockets, there is [netstack](../netstack/README.md), which is built on this and also
listens, finds addresses and serves many at a time. This page is for those who build
something like that, or who want to look inside.

## A first program

What does a line that loses packets do to a download?

<!-- example: examples/tcp_loss.cpp -->
```cpp
// What does a line that loses packets do to a download? A megabyte, twenty times over each.
#include "tcp_line.hpp"
#include <cstdio>

// Downloads `file` from the server and returns how long it took, or max() if it failed.
vtr::time::duration download(line& wire, std::span<const std::byte> file) {
  std::span<const std::byte> rest = file;
  std::vector<std::byte> room(64 * 1024);
  std::size_t arrived = 0;
  do {
    rest = rest.subspan(wire.server.tcp.write(rest)); // takes what it has room for
    while (const std::size_t n = wire.client.tcp.read(room))
      arrived += n;
    if (arrived == file.size())
      return wire.now.since_epoch();
  } while (wire.step());
  return vtr::time::duration::max();
}

int main() {
  const std::vector<std::byte> file(1'000'000);
  std::puts("lost  fastest   middle  slowest");
  for (const unsigned loss : {0u, 1u, 3u, 10u}) {
    std::vector<vtr::time::duration> took;
    for (unsigned seed = 1; seed <= 20; ++seed) {
      line::settings settings; // 20 ms each way
      settings.loss_percent = loss;
      settings.seed = seed;
      line wire(settings);
      took.push_back(download(wire, file));
    }
    std::ranges::sort(took);
    std::printf("%2u %%", loss);
    for (const auto time : {took.front(), took[10], took.back()})
      std::printf("  %5.1f s", static_cast<double>(time.count_ms()) / 1000);
    std::puts("");
  }
}
```

<!-- output: examples/tcp_loss.out -->
```text
lost  fastest   middle  slowest
 0 %    0.5 s    0.5 s    0.5 s
 1 %    0.8 s    3.0 s    4.6 s
 3 %    3.7 s    6.2 s    8.4 s
10 %   12.6 s   25.7 s   70.6 s
```

One segment lost in a hundred, and the usual download takes six times as long. The line is
not slower: the sender takes a loss for a sign that it is full, and halves what it has
under way. That rule is called Reno, and there is another, CUBIC, which you choose when
you configure the build: `-DVTR_TCP_CUBIC=1`.

`write` takes what there is room for and returns how much that was, `read` gives what has
arrived. Between the two is `line`, a small network that this example simulates. In a
program for a real network, your own code takes its place.

Include `<vtr/tcp/tcp.hpp>` and link `vtr::tcp`. In all listings here `tcp` is short for
`vtr::tcp`, and `instant` for `vtr::time::instant`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What a connection wants from you

The heart of that file, with two ends and a clock that jumps:

<!-- example: examples/tcp_line.hpp#line -->
```cpp
// One end: a connection and the memory that it works in.
struct end {
  std::vector<std::byte> received, sending;
  tcp::connection tcp;

  end(std::size_t buffer, const tcp::config& options) : received(buffer), sending(buffer) {
    tcp.reset(received, sending, options);
  }
};

class line {
public:
  struct settings {
    unsigned loss_percent = 0;
    unsigned seed = 7;                                       // another number, other losses
    vtr::time::duration delay = vtr::time::milliseconds(20); // for each way
    std::size_t buffer = 256 * 1024;                         // for each direction, at each end
    tcp::config options;
  };
  explicit line(const settings& s)
      : client(s.buffer, s.options), server(s.buffer, s.options), settings_(s), chance_(s.seed) {
    client.tcp.open_active(tcp::seq{1000}, now); // a fixed number: only for a simulation
  }

  // Goes on to the next thing that happens. False: nothing ever will.
  bool step() {
    collect(client, server);
    collect(server, client);
    const instant arrival = on_the_way_.empty() ? instant::max() : on_the_way_.front().at;
    const instant timer = std::min(client.tcp.next_deadline(), server.tcp.next_deadline());
    if (std::min(arrival, timer) == instant::max())
      return false;
    now = std::max(now, std::min(arrival, timer));
    if (arrival <= timer) {
      const letter next = std::move(on_the_way_.front());
      on_the_way_.pop_front();
      deliver(next);
    } else {
      client.tcp.on_timer(now);
      server.tcp.on_timer(now);
    }
    return true;
  }

  instant now{};
  end client, server;
  bool cut = false;     // nothing arrives any more
  bool refuses = false; // no program listens at the server

private:
  struct letter {
    instant at;
    end* to;
    tcp::segment segment;
    std::vector<std::byte> data;
  };

  // Takes everything that `from` wants to send now.
  void collect(end& from, end& to) {
    while (const auto out = from.tcp.next_output(now)) {
      letter mail{now + settings_.delay, &to, out->seg,
                  std::vector<std::byte>(out->payload_length)};
      from.tcp.copy_payload(*out, mail.data);
      const bool lost = cut || chance_() % 100 < settings_.loss_percent;
      if (!lost)
        on_the_way_.push_back(std::move(mail));
    }
  }

  void deliver(const letter& mail) {
    tcp::segment arrived = mail.segment;
    arrived.payload = mail.data;
    if (mail.to == &server && refuses) {
      tcp::segment no; // "nobody here", which an operating system sends for a closed port
      no.flags = tcp::flag::rst | tcp::flag::ack;
      no.acknowledgment = arrived.sequence + arrived.length();
      client.tcp.on_segment(no, now);
    } else if (mail.to == &server && !opened_) {
      opened_ = true;
      server.tcp.open_passive(arrived, tcp::seq{5000}, now);
    } else {
      mail.to->tcp.on_segment(arrived, now);
    }
  }

  settings settings_;
  std::deque<letter> on_the_way_; // in order: each takes the same time
  std::mt19937 chance_;           // the same losses in every run
  bool opened_ = false;
};
```

Whatever carries the segments, the loop has these four parts:

- **Send:** call `next_output(now)` until it returns nothing, after everything that you do
  with a connection. `copy_payload` fills in the data. Once a segment is on its way you
  can forget it: if it gets lost, the connection makes it again.
- **Receive:** `on_segment(segment, now)`. The data is copied, so the packet may go.
- **Wait** no longer than `next_deadline()`, and then call `on_timer(now)`. A call that
  comes early does no harm, and one that comes late only delays what was due. Without any,
  a loss at the end of what you send is never made good.
- **Open:** `open_active` calls, `open_passive` answers. It takes any segment for the
  start of a connection, so look first whether it is one, as `asks_to_connect` does below.

`now` counts nanoseconds from any starting point, on a clock that never goes back.

## A web server that is the whole computer

On a real network a segment travels in an IP packet. This makes one, and is all that there
is between a connection and [ip](../ip/USAGE.md):

<!-- example: examples/tcp_page.hpp#pack -->
```cpp
// Makes the packet that carries `segment`, whose data is in place behind the headers.
std::span<const std::byte> pack(packet_room& room, tcp::segment segment, std::size_t data_size,
                                address_and_port from, address_and_port to) {
  const std::size_t head = tcp::header_length(segment);
  const std::size_t size = ip::header_size + head + data_size;
  segment.source_port = from.port;
  segment.destination_port = to.port;
  tcp::write(std::span(room).first(size).subspan(ip::header_size), segment, from.address,
             to.address);
  ip::write(room, {.tos = segment.ecn, // a mark by which routers say that they are full
                   .total_length = static_cast<std::uint16_t>(size),
                   .dont_fragment = true,
                   .protocol = ip::proto::tcp,
                   .source = from.address,
                   .destination = to.address});
  return std::span(room).first(size);
}

// The packet for what `connection` wants to send.
std::span<const std::byte> pack(packet_room& room, const tcp::connection& connection,
                                const tcp::outgoing& out, address_and_port from,
                                address_and_port to) {
  const std::size_t data_at = ip::header_size + tcp::header_length(out.seg);
  connection.copy_payload(out, std::span(room).subspan(data_at, out.payload_length));
  return pack(room, out.seg, out.payload_length, from, to);
}
```

Around it, a server for one visitor at a time:

<!-- example: examples/tcp_page.hpp#server -->
```cpp
class page_server {
public:
  // `random` gives numbers that nobody can guess: who guesses the first number of a
  // connection can write into it from anywhere. A `page` over 4096 bytes is refused.
  page_server(ip::interface_config net, std::uint16_t port, std::string_view page,
              std::uint32_t (*random)())
      : net_(net), me_{net.address, port}, page_(page), random_(random) {}

  // Takes a packet from the network. `send` gets each packet that goes out.
  void on_packet(std::span<const std::byte> packet, instant now, auto&& send) {
    const auto outer = ip::parse(packet, true);
    if (!outer || outer->h.destination != me_.address || outer->h.protocol != ip::proto::tcp ||
        outer->h.is_fragment() || !is_a_machine(outer->h.source))
      return;
    const ipv4_address from = outer->h.source;
    auto in = tcp::parse(outer->payload, from, me_.address, true);
    if (!in)
      return;
    in->ecn = outer->h.tos & 3;

    const address_and_port visitor{from, in->source_port};
    const bool to_us = in->destination_port == me_.port;
    const bool busy = !visitor_.finished() && visitor_.current() != tcp::state::time_wait;
    if (to_us && visitor == who_ && !visitor_.finished()) {
      visitor_.on_segment(*in, now);
    } else if (to_us && !busy && asks_to_connect(*in)) {
      who_ = visitor;
      request_end_ = 0;
      visitor_.reset(received_, sending_, {}, &few_objections_);
      visitor_.open_passive(*in, tcp::seq{random_()}, now, random_());
      give_up_ = now + vtr::time::seconds(20);
    } else if (!in->has(tcp::flag::rst)) {
      refuse(*in, visitor, send);
    }
    on_timer(now, send);
  }

  // Call this when next_deadline() has come.
  void on_timer(instant now, auto&& send) {
    visitor_.on_timer(now);
    answer();
    const bool served = visitor_.finished() || visitor_.current() == tcp::state::time_wait;
    if (!served && now >= give_up_)
      visitor_.abort(); // too slow, or gone: the next one, please
    if (served || now >= give_up_)
      give_up_ = instant::max();
    packet_room room;
    while (const auto out = visitor_.next_output(now))
      send(pack(room, visitor_, *out, me_, who_));
  }
  instant next_deadline() const { return std::min(visitor_.next_deadline(), give_up_); }

private:
  // Whether another machine can have this address.
  bool is_a_machine(ipv4_address from) const {
    const auto first = from.octet(0);
    return first != 0 && first != 127 && first < 224 && from != net_.address &&
           (net_.prefix_length >= 31 || from != net_.subnet_broadcast());
  }

  // The first segment of a connection. The two other marks say that it knows about `ecn`.
  static bool asks_to_connect(const tcp::segment& in) {
    return (in.flags & ~(tcp::flag::ece | tcp::flag::cwr)) == tcp::flag::syn;
  }

  // Reads up to the empty line that ends a request, and then answers, whatever it was.
  void answer() {
    std::byte b[1];
    while (visitor_.read(b) == 1) {
      if (visitor_.write_shut()) // answered: read what else comes, and forget it
        continue;
      constexpr std::string_view end = "\r\n\r\n";
      const char c = std::to_integer<char>(b[0]);
      request_end_ = c == end[request_end_] ? request_end_ + 1 : c == '\r' ? 1 : 0;
      if (request_end_ < end.size())
        continue;
      if (visitor_.write(std::as_bytes(std::span(page_))) < page_.size())
        return visitor_.abort(); // larger than sending_: no page is better than half of one
      visitor_.shutdown_write();
    }
    if (visitor_.eof())
      visitor_.shutdown_write(); // the visitor will ask for nothing more
  }

  // Tells the sender of a segment that belongs to nothing here to stop.
  void refuse(const tcp::segment& in, address_and_port to, auto&& send) {
    tcp::segment no;
    no.flags = tcp::flag::rst;
    if (in.has(tcp::flag::ack)) {
      no.sequence = in.acknowledgment;
    } else {
      no.flags |= tcp::flag::ack;
      no.acknowledgment = in.sequence + in.length();
    }
    packet_room room;
    send(pack(room, no, 0, {me_.address, in.destination_port}, to));
  }

  ip::interface_config net_;
  address_and_port me_;
  std::string_view page_; // it has to fit into sending_
  std::uint32_t (*random_)();
  std::array<std::byte, 4096> received_, sending_;
  tcp::challenge_limiter few_objections_; // ten answers a second to forged resets
  tcp::connection visitor_;
  address_and_port who_{};
  std::size_t request_end_ = 0; // how much of the empty line has come
  instant give_up_ = instant::max();
};
```

<!-- output: examples/tcp_page.out -->
```text
HTTP/1.0 200 OK

The door is closed.
(8 packets, the browser is CLOSED)
a silent visitor: ESTABLISHED
the next one: refused
the place is free after 21 s
```

Eight packets, from the first to the last. A real browser's TCP gets on with it too: over
a virtual network device, Linux's `curl` fetched a page of 4000 bytes, also when every
tenth packet was thrown away. We tried that by hand; no test here repeats it.

Five things in it are not TCP, and a server without them works until it meets the wrong
visitor:

- **Two numbers must be secrets,** the first number of a connection and the offset of its
  timestamps, `open_passive`'s last argument. Take both from a random number generator
  made for that. Who guesses the first can write into the connection, and without the
  second every segment tells how long your device has been running.
- **Someone connects and says nothing.** To TCP that is a perfectly good connection, for
  years. So `give_up_`.
- **Someone says more than you want to hear.** Read it and drop it, as `answer` does. A
  connection that ends with something unread resets the other end, which may then lose
  the last part of your answer.
- **A segment for a connection that you do not have** gets a refusal, `rst`. Without it,
  the other end tries for minutes.
- **The address that a packet comes from** may be nonsense, even your own.

Two things are missing. Visitors who never finish connecting soon take the only place, and
[netstack](../netstack/README.md) has an answer to that. And a router that finds a packet
too large says so by ICMP, which this server does not read. The connection finds out by
itself after a second or so; `set_path_mtu` would tell it at once.

## When it goes wrong

Nothing throws. When a connection has ended, `finished()` is true, and if it ended badly
`error()` holds the reason, a `vtr::io::error` whose text is `vtr::io::to_string(*error)`.
A connection that was never opened counts as finished too, without an error, so look only
after `open_active` or `open_passive`.

This is how trouble looks from the side that called:

<!-- output: examples/tcp_trouble.out -->
```text
nobody listens             connection refused after 0 s
no answer at all           timed out after 183 s
the other end gives up     connection reset after 0 s
cut, with data under way   timed out after 342 s
cut, with nothing to say   still open after a day
the same, with keepalive   timed out after 149 s
the other end never reads  still open after a day
```

The two that stay open are not mistakes:

- **A cut cable, with nothing to say.** TCP then sends nothing, so nobody notices. Set
  `keepalive` in `tcp::config`, and it asks after `keepalive_idle`, two hours by default,
  and then `keepalive_probes` times, 9, with `keepalive_interval`, 75 seconds, between
  them. The example sets the first to a minute and the last to ten seconds. Turn it off
  with `set_keepalive(false, now)` before you call `shutdown_write()`: after that it ends
  the connection without asking, though the other end may be alive (a mistake in the
  library, in the list below).
- **An end that does not read, but answers.** It is alive, so you need a limit of your
  own, as `give_up_` above.

`max_syn_retransmissions` and `max_retransmissions` set how long the second and the fourth
line take. `abort()` ends a connection at once and tells the other end. Keep taking
segments from it: that message is one, and it may be sent twice.

A normal end takes both sides:

- `shutdown_write()` says "that was all from me". Everything written before it still
  goes out.
- `eof()` turns true when the other end has said the same. There may still be data to
  read then, so read until `read` gives 0.
- `finished()` turns true at the side that said it last. The other stays in `time_wait`
  for a minute, to answer if its last segment got lost. If you `reset` it earlier for a
  new connection, the other end may see an error after a good end.

Beware of `orphan(now)`, which says that you will read no more. If something is unread, or
still arrives, it resets the connection, and what the other end has not got by then is
lost.

## What it costs

- **Memory:** 1488 bytes for a `tcp::connection` on a 64-bit machine, and the two buffers
  that you give to `reset`, which must outlive it. The first is for what arrived and is
  not read yet, the second for what is sent and not confirmed yet. Nothing is allocated.
- **Speed over distance:** at most one buffer's worth in each round trip, and the smaller
  buffer counts, the sender's `sending` or the receiver's `received`. With 4 KB and 40 ms
  that is 100 KB a second, on any line. So a buffer should hold the speed that you want
  times the round trip. A connection also starts slowly and speeds up, so a short transfer
  stays below that.
- **Coroutines:** none.

The size falls to 848 bytes when everything optional is left out, when you configure the
build: `-DVTR_TCP_SACK=0`, and `TIMESTAMPS`, `ECN` and `RACK` in the same way. The price
is slower repair after losses. [The README](README.md#limits-and-frames) says what each of
them is for.

## Testing your program

`tcp_line.hpp` is what the examples test with, a hundred lines. Copy it: cut the line, let
it lose what you want, and let a day pass. The clock is a number, so nothing waits, and
the random numbers have a fixed start, so a failure comes again. It can be long and lose
packets, but not narrow: any amount arrives after the same delay.

To try your packets against another TCP, a TUN device gives them to Linux's. A program in
`unshare -rn` can make one without being root, in a network of its own.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This repository's web servers run on it, by way of netstack. It is hard to use by itself:
the network around it is written by each program, and that part is where the mistakes are.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `#include "tcp_line.hpp"` breaks 1: a first program needs a network, and has to bring a
  hundred lines for it. Wanted: `tcp::testing::line`, in the library.
- `client.tcp.open_active(tcp::seq{1000}, now); // a fixed number: only for a simulation`
  breaks 5: a number that must be a secret can be anything, and the offset of the
  timestamps, which should be one too, is zero if you forget it. Wanted:
  `open_active(secret, me, peer, now)`, which makes both.
- `segment.source_port = from.port;` breaks 4: a segment comes out without its ports, and
  one that is sent so goes nowhere. Wanted: `tcp::write_packet(room, connection, out,
  from, to)`, the whole function `pack`.
- `no.acknowledgment = in.sequence + in.length();` breaks 4: each program writes the
  refusal, by a rule that is easy to get wrong. Wanted: `tcp::refusal(segment)`.
- `if (visitor_.write_shut()) // answered: read what else comes, and forget it` breaks 4:
  a safe end is a loop that each program writes, and `orphan`, which looks like the short
  way, can lose the answer. Wanted: `close(now, limit)`, which does what the loop does.
- `s.options.keepalive = true;` breaks 5: after `shutdown_write()` it counts questions that
  it never sends, and ends a connection whose other end is alive. Wanted: it asks.
- `visitor_.abort(); // too slow, or gone: the next one, please` breaks 5: some of the
  ended connection's timers run on, and minutes later it may send a second reset. Wanted:
  one reset, and then nothing.
- `if (!served && now >= give_up_)` breaks 4: a limit for a visitor who is slow or silent
  is written by each program. Wanted: `config::give_up_after`.
- Held by the release check: `vtr/tcp/tcp.hpp config`.
