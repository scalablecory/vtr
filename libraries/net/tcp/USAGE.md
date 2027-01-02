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

A web server with a TCP of its own, which `curl` or a browser on the machine can visit.
Linux plays the network here. Its TUN device is a network interface on one side, and on
the other a file from which a program reads the packets sent there, one at a time, and
into which it writes its own. So you can try on your desk what is meant for a board,
against a TCP that you did not write.

<!-- example: examples/tcp_web.cpp -->
```cpp
// A web server that brings its own TCP. Linux hands it whole packets, through a TUN device.
#include "page_server.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <unistd.h>

instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int failed(const char* what) {
  std::perror(what);
  return 1;
}

int main() {
  // A wire: one end is the network interface tun0 of Linux, the other is this file.
  const int wire = open("/dev/net/tun", O_RDWR);
  ifreq device{{"tun0"}, {}};
  device.ifr_flags = IFF_TUN | IFF_NO_PI; // whole IP packets, and nothing around them
  if (wire < 0 || ioctl(wire, TUNSETIFF, &device) < 0)
    return failed("tun0");

  vtr::random::key secret{0, 0};
  if (getrandom(&secret, sizeof secret, 0) != sizeof secret)
    return failed("random numbers");

  const auto address = vtr::io::ipv4_address::from_octets(192, 0, 2, 2);
  page_server server({.address = address, .prefix_length = 24}, 80,
                     "HTTP/1.0 200 OK\r\n\r\nHello from a TCP of our own.\n", secret);
  const auto send = [wire](const ip::written& packet) {
    if (packet && write(wire, packet->data(), packet->size()) < 0)
      std::perror("a packet is lost"); // the connection will send it again
  };
  std::puts("http://192.0.2.2/ is open");
  std::fflush(stdout);

  for (;;) {
    const auto wait = (server.next_deadline() - now()).count_ms() + 1;
    pollfd incoming{wire, POLLIN, 0};
    if (poll(&incoming, 1, static_cast<int>(std::clamp<long>(wait, 0, 60'000))) > 0) {
      std::array<std::byte, 1500> packet;
      const auto size = read(wire, packet.data(), packet.size());
      if (size < 0)
        return failed("tun0");
      server.on_packet(std::span(packet).first(static_cast<std::size_t>(size)), now(), send);
    }
    server.on_timer(now(), send);
  }
}
```

Linux's own TCP is the other end of the wire. In a network that `unshare -rn` makes for
one shell, you can try it without being root, if your system has `/dev/net/tun` and allows
such networks. In this repository the program is the target `tcp_web`; go to where it was
built:

<!-- output: examples/tcp_web.out -->
```text
$ unshare -rn
# ip tuntap add dev tun0 mode tun
# ip address add 192.0.2.1/24 dev tun0
# ip link set tun0 up
# ./tcp_web &
http://192.0.2.2/ is open
# curl -si http://192.0.2.2/
HTTP/1.0 200 OK

Hello from a TCP of our own.
# curl -sS http://192.0.2.2:81/
curl: (7) Failed to connect to 192.0.2.2 port 81 ...
```

Four commands give Linux its end of the wire, the address 192.0.2.1, and start the
program, which has 192.0.2.2. Port 80 answers. Nobody is at port 81, and `curl` hears so
at once.

For your browser, the wire has to be in the network where the browser is. In an ordinary
shell, type the three `ip` commands with `sudo`, the first with `user $USER` at its end,
and start the program as yourself. The addresses are among those kept for examples, so
they are in nobody's way, and `sudo ip link delete tun0` takes everything back.

The program itself is a loop. It waits for a packet, but no longer than the server allows,
hands over what came, and sends what the server gives to `send`. All that is TCP is in
`page_server`, the next listing, which knows nothing of Linux. On a board, the time, the
random numbers and the packets come from elsewhere. An Ethernet port gives frames and not
packets, and somebody has to answer when others ask for your address:
[ethernet](../ethernet/USAGE.md) does both.

For a page of your own, change the text, which is the whole answer, its first line and the
empty line included. The address is free to choose in the network of `tun0`, and so is the
port.

Include `<vtr/tcp/tcp.hpp>`, and `<vtr/tcp/packet.hpp>` for whole packets, and link
`vtr::tcp`. In all listings here `tcp` is short for `vtr::tcp`, `ip` for `vtr::ip`, and
`instant` for `vtr::time::instant`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## The server inside

This is `page_server.hpp`, which both programs with this server include. It gets whole
packets and gives back others, for one visitor at a time:

<!-- example: examples/page_server.hpp -->
```cpp
// A web server that is a whole computer: IPv4 packets in, IPv4 packets out, one visitor at
// a time. tcp_web.cpp puts it on a real network, tcp_page.cpp on a simulated one.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tcp/limited_connection.hpp>
#include <vtr/tcp/packet.hpp>

namespace ip = vtr::ip;
namespace tcp = vtr::tcp;
using vtr::io::ipv4_endpoint;
using vtr::time::instant;
using vtr::time::seconds;

class page_server {
public:
  // `secret` comes from the machine's random numbers: who guesses the first number of a
  // connection can write into it from anywhere. `page` has to outlive
  // the server, and whoever asks for one over 4096 bytes is cut off.
  page_server(ip::interface_config net, std::uint16_t port, std::string_view page,
              const vtr::random::key& secret)
      : net_(net), me_(net.address, port), page_(page), secret_(secret) {}

  // Takes a packet from the network. `send` gets each packet that goes out, or why there is none.
  void on_packet(std::span<const std::byte> packet, instant now, auto&& send) {
    const auto outer = ip::parse(packet, ip::verify::yes);
    if (!outer || outer->h.destination != net_.address || !net_.can_answer(outer->h.source))
      return;
    const auto in = tcp::parse(*outer, ip::verify::yes);
    if (!in)
      return;
    if (in->to == me_ && in->from == who_ && !visitor_.finished()) {
      visitor_.on_segment(in->segment, now);
    } else if (in->to == me_ && in->segment.opens()) {
      if (!visitor_.reusable())
        return; // the place is taken: no answer, and the visitor's TCP soon asks again
      who_ = in->from;
      ended_ = 0;
      visitor_.reset(received_, sending_, {.largest_window = 4096}, &few_objections_);
      visitor_.open_passive(in->segment, secret_, me_, who_, now);
      visitor_.give_up_at(now + seconds(20)); // too slow, or gone: the next one, please
    } else if (const auto no = tcp::refusal(in->segment)) {
      send(tcp::write_packet(room_, *no, in->to, in->from));
    }
    on_timer(now, send);
  }

  // Call this when next_deadline() has come.
  void on_timer(instant now, auto&& send) {
    visitor_.on_timer(now);
    answer(now);
    while (const auto out = visitor_.next_output(now))
      send(tcp::write_packet(room_, visitor_, *out, me_, who_));
  }
  instant next_deadline() const { return visitor_.next_deadline(); }

private:
  // Reads up to the empty line that ends a request, and then answers, whatever it was.
  void answer(instant now) {
    constexpr std::string_view end = "\r\n\r\n";
    std::byte b[1];
    while (ended_ < end.size() && visitor_.read(b) == 1) {
      const char c = std::to_integer<char>(b[0]);
      ended_ = c == end[ended_] ? ended_ + 1 : c == '\r' ? 1 : 0;
      if (ended_ == end.size() && visitor_.write(std::as_bytes(std::span(page_))) < page_.size())
        return visitor_.abort(); // larger than sending_: no page is better than half of one
    }
    if (ended_ == end.size() || visitor_.eof())
      visitor_.close(now, seconds(5)); // what else the visitor says is read and forgotten
  }

  ip::interface_config net_;
  ipv4_endpoint me_, who_;
  std::string_view page_; // it has to fit into sending_
  vtr::random::key secret_;
  vtr::paged_buffer_pool<> received_{4096}; // holds what came and is not read yet
  std::array<std::byte, 4096> sending_;
  std::array<std::byte, 1500> room_;
  tcp::challenge_limiter few_objections_; // ten answers a second to forged resets
  tcp::limited_connection visitor_;
  std::size_t ended_ = 0; // how much of the empty line has come
};
```

Whatever carries the segments, a connection wants the same four things from you:

- **Open:** `open_active` calls, `open_passive` answers a segment that `opens()` one.
- **Receive:** `on_segment(segment, now)`. The data is copied, so the packet may go.
- **Send:** call `next_output(now)` until it returns nothing, after everything that you do
  with a connection. `write_packet` makes the packet and returns it, or an `ip::error`.
  Once it is on its way you can forget it: if it gets lost, the connection makes it again.
- **Wait** no longer than `next_deadline()`, and then call `on_timer(now)`. A call that
  comes early does no harm, and one that comes late only delays what was due. Without any,
  a loss at the end of what you send is never made good.

`now` counts nanoseconds from any starting point, on a clock that never goes back.

What you want to say goes in with `write`, which takes what there is room for and returns
how much that was. `read` gives what has arrived.

Four things a connection leaves to you. A server without them works, until the wrong
visitor comes:

- **A secret.** Who guesses the first number of a connection can write into it, and the
  timestamps of a segment can tell how long your device has been running. Both opening
  calls make these numbers from the `key` that you give them, the two ends and the time.
  The key is 16 bytes from a random number generator made for that, once for each start of
  the program.
- **Someone connects and says nothing.** To TCP that is a perfectly good connection, for
  years. So `give_up_at`, which ends it at a time that you choose.
- **Someone says more than you want to hear.** A connection that ends with something unread
  resets the other end, which may then lose the last part of your answer. `close(now,
  limit)` sends what you have written, reads and forgets what still comes, and ends when
  the other side has ended too, or at the limit. Of all the limits that you set the
  earliest stands, so calling it again gives nobody more time.
- **A segment for a connection that you do not have** gets a `refusal`. Without it, the
  other end tries for minutes.

`give_up_at` and `close` belong to `limited_connection`. A `connection` has all the rest,
and is for those who watch the time themselves.

Whoever comes while the place is taken gets no answer. A visitor's TCP then asks again,
after a second at first and then less and less often, and is let in when the place is
free. Some browsers open a connection in reserve and say nothing on it, and that is a
silent visitor like any other.

Two things are missing. Visitors who never finish connecting can keep the only place
taken, and [netstack](../netstack/README.md) has an answer to that. And a router that
finds a packet too large says so by ICMP, which this server does not read. The connection
finds out by itself after a second or so; `set_path_mtu` would tell it at once.

For IPv6 only the types change: `ip::v6::parse` instead of `ip::parse`, and
`ipv6_endpoint`. `tcp::parse`, `write_packet` and the opening calls have the same names.

## When it goes wrong

Nothing throws. When a connection has ended, `finished()` is true, and if it ended badly
`error()` holds the reason, a `vtr::io::error` whose text is `vtr::io::to_string(*error)`.
A connection that was never opened counts as finished too, without an error, so look only
after `open_active` or `open_passive`.

This is how trouble looks from the side that called (`examples/tcp_trouble.cpp`):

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
  them. The example sets the first to a minute and the last to ten seconds. It goes on
  asking after `shutdown_write()`, until the other end has said its last as well.
- **An end that does not read, but answers.** It is alive, so you need a limit of your
  own, as `give_up_at` above.

`max_syn_retransmissions` and `max_retransmissions` set how long the second and the fourth
line take. `abort()` ends a connection at once and tells the other end. That message is a
segment like the others, so call `next_output` once more. After it there is nothing left
to do, and `next_deadline()` is `instant::max()`.

An answer that you write in small pieces goes out in as many small packets when you call
`next_output` between them. Write all but the last with `write(piece, true)`, which says
that more follows: the connection then keeps what doesn't fill a packet. The last,
`write(piece)`, sends it along. Never end with a `true`: those bytes would stay until
`release()` or `shutdown_write()`. Give the connection a send buffer for at least four
full packets, 6 KB on most lines: with a smaller one it keeps nothing back.

A normal end takes both sides, and `close` does it all. By hand it is:

- `shutdown_write()` says "that was all from me". Everything written before it still
  goes out.
- `eof()` turns true when the other end has said the same. There may still be data to
  read then, so read until `read` gives 0.
- `finished()` turns true at the side that said it last. The other stays in `time_wait`
  for a minute, to answer if its last segment got lost. `reusable()` is true in both, and a
  new connection may then take the object. If you do that early, the other end may see an
  error after a good end.

Beware of `connection::orphan(now)`, which says that you will read no more. If something is
unread, or still arrives, it resets the connection, and what the other end has not got by
then is lost.

A packet that does not come out is an `ip::error`, with its text in `ip::describe`:
`tcp::parse` refuses what is damaged, cut into pieces or not TCP, and `write_packet` a
buffer that is too small. Then `not_sent` gives the segment back to the connection.

## What it costs

- **Memory:** 1448 bytes for a `tcp::connection` on a 64-bit machine, 16 more for a
  `limited_connection`, and what you give to `reset`, which must outlive it: a pool and a
  buffer. From the pool it takes buffers for what arrived and is not read yet, and gives
  them back as you read. The buffer is for what is sent and not confirmed yet.
  `largest_window` bounds the first; without it a visitor whose bytes nobody reads can
  fill 64 KiB, and one whose bytes you read quickly more once you stop.
- **Speed over distance:** at most one buffer's worth in each round trip when you send.
  With 4 KB and 40 ms that is 100 KB a second, on any line. So the buffer should hold the
  speed that you want times the round trip. What you receive needs no such number: the
  window grows with the speed at which you read, up to `largest_window`. A connection also
  starts slowly and speeds up, so a short transfer stays below that.
- **Coroutines:** none.

The size of a `connection` falls to 944 bytes when everything optional is left out, when
you configure the build: `-DVTR_TCP_SACK=0`, and `TIMESTAMPS`, `ECN` and `RACK` in the
same way. The price is slower repair after losses. [The
README](README.md#limits-and-frames) says what each of them is for.

## Testing your program

Time is a number that you pass, and packets are bytes, so a test needs no network and does
not wait. Here the same `page_server` has two simulated visitors. The first connects and
says nothing, which holds the place for 20 seconds:

<!-- output: examples/tcp_page.out -->
```text
 0 s  the silent one: ESTABLISHED
 0 s  the next one: SYN-SENT
31 s  the next one: ESTABLISHED
HTTP/1.0 200 OK

The door is closed.
31 s  the next one: CLOSED
```

The second one's TCP asked after 1, 3, 7 and 15 seconds, and got in when it asked
after 31. The program is `examples/tcp_page.cpp`, and it is done in a moment.

### A line that loses packets

To test a protocol of your own above TCP, or to see what a bad line does to it, take
`<vtr/tcp/testing/line.hpp>`: two connections, `client` and `server`, with a simulated
line between them. Its random numbers have a fixed start, so each run is the same, and a
failure comes again. What does such a line do to a download?

<!-- example: examples/tcp_loss.cpp -->
```cpp
// What does a line that loses packets do to a download? A megabyte, twenty times over each.
#include <algorithm>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/tcp/testing/line.hpp>

using vtr::tcp::testing::line;

// Downloads `file` from the server and returns how long it took, or max() if it failed.
vtr::time::duration download(line& wire, std::span<const std::byte> file) {
  std::span<const std::byte> rest = file;
  std::vector<std::byte> room(64 * 1024);
  std::size_t arrived = 0;
  do {
    rest = rest.subspan(wire.server.write(rest)); // takes what it has room for
    while (const std::size_t n = wire.client.read(room))
      arrived += n;
    if (arrived == file.size())
      return wire.now.since_epoch();
  } while (wire.step());
  return vtr::time::duration::max();
}

int main() {
  const std::vector<std::byte> file(1'000'000);
  std::puts("lost  fastest   middle  slowest");
  for (const int percent : {0, 1, 3, 10}) {
    std::vector<vtr::time::duration> took;
    for (unsigned seed = 1; seed <= 20; ++seed) {
      line wire({.loss = percent / 100.0, .seed = seed}); // 20 ms each way
      took.push_back(download(wire, file));
    }
    std::ranges::sort(took);
    std::printf("%2d %%", percent);
    for (const auto time : {took.front(), took[10], took.back()})
      std::printf("  %5.1f s", static_cast<double>(time.count_ms()) / 1000);
    std::puts("");
  }
}
```

<!-- output: examples/tcp_loss.out -->
```text
lost  fastest   middle  slowest
 0 %    0.4 s    0.4 s    0.4 s
 1 %    0.4 s    2.6 s    4.0 s
 3 %    4.3 s    5.7 s    8.1 s
10 %   13.0 s   39.3 s   79.6 s
```

One segment lost in a hundred, and the usual download takes five times as long. The line
is not slower: the sender takes a loss for a sign that it is full, and halves what it has
under way. That rule is called Reno, and there is another, CUBIC, which you choose when
you configure the build: `-DVTR_TCP_CUBIC=1`.

`step()` goes on to the next thing that happens, and is false when nothing ever will. The
clock is `now`. What the line does is in `trouble`, and you can change it at any time:
`trouble.cut = true` cuts it, `loss` and `reorder` are parts from 0 to 1, `latency` is the
time for each way. The line can be long and lose packets, but not narrow: any amount
arrives after the same delay.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

This repository's web servers run on the `connection`, by way of netstack. A small server
of your own, or a test of a protocol above TCP, is ready to be written as above. A test
visits the server on this page with `curl`, so its other end is Linux's TCP, on a wire
that loses nothing. The whole packets and `limited_connection` have tests of their own,
and no image uses them yet. For many visitors at a time, take netstack.

- Held by the release check: `vtr/tcp/tcp.hpp config`.
