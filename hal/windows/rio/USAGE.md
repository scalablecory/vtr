# rio: many UDP packets, few calls to Windows

A game server hears from all its players at about the same time, sixty times a second, and
answers each of them. With an ordinary socket every packet is a call into Windows, on the
way in and on the way out. Windows' Registered I/O takes them by the batch: a program
leaves empty buffers with Windows, which fills them as packets arrive, and puts a whole
round of answers in a queue that one call hands over. In plain C++ that is a completion
queue, registered memory, offsets and a rule for every step. Here it is a UDP socket.

The gain, on a Ryzen 9 5950X, over loopback: both ends are in one program, and no packet
leaves the machine. Each row is one packet of 1,200 bytes, sent and received, in bursts of
32, with a coroutine for each receive and each send:

| | |
|---|---|
| an ordinary socket on a completion port ([`iocp`](../iocp/USAGE.md)) | 10.1 µs |
| `rio` | 5.7 µs |
| `rio`, each burst one send that Windows cuts | 2.7 µs |

We have not measured it over a real network card. There, every row also pays for the card's
driver and its interrupts, so we expect a smaller gain in proportion. Some cards cut a
large send themselves, which would help the last row.

**Do you need it?**

- **Not for a few thousand packets a second.** An ordinary socket is simpler, and it is
  the safer one: Windows keeps what you have not read in a buffer that can be made large.
  Here, what finds no empty buffer is lost. [`iocp`](../iocp/USAGE.md) has such a socket,
  used the same way, and so have Winsock and
  [Asio](https://think-async.com/Asio/).
- **To send one large thing,** a plain Winsock socket does as well: its option
  `UDP_SEND_MSG_SIZE` has Windows cut a send, as below. Of vtr's sockets, only `rio`'s do
  that.
- **Registered I/O by hand** makes the same calls to Windows, and leaves you free in how
  you use threads. Here one thread does it all. We have not measured one against the
  other.

You need Clang 20 on Linux, in WSL for example, as `iocp`'s guide says.

## A first program

<!-- example: examples/rio_first.cpp -->
```cpp
// The server of a game. Players send their moves over UDP, all at about the same time, and the
// server sends the news to each of them. The players are in this program too, on ordinary
// sockets, so that it runs alone.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/rio/datagram.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;
namespace rio = vtr::rio;

namespace {

constexpr io::ipv4_endpoint this_machine{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr int most_players = 32;

vtr::lease packet_of(vtr::buffer_pool& packets, std::string_view text) {
  vtr::lease packet = packets.try_acquire();
  if (packet)
    std::memcpy(packet.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
  return packet;
}

struct game {
  vtr::exec::executor& loop;
  rio::udp_socket socket;
  vtr::paged_buffer_pool<> packets{256};
  std::vector<io::ipv4_endpoint> players{};

  // Takes the moves as they come, until `stop`.
  vtr::task<void> listen(io::cancel_token stop) {
    while (!stop.requested()) {
      bool failed = true;
      try {
        if (vtr::lease packet = packets.try_acquire()) {
          const auto move = co_await socket.receive_from(std::move(packet), stop);
          failed = !move.status;
          if (move.status)
            welcome(move.status->source);
        }
      } catch (const vtr::failure& e) {
        std::printf("a move: %s\n", e.what());
      }
      if (failed) // never ask again at once
        (void)co_await loop.sleep_for(vtr::time::milliseconds(10), stop);
    }
  }
  void welcome(io::ipv4_endpoint player) {
    const bool known = std::ranges::find(players, player) != players.end();
    if (!known && players.size() < most_players)
      players.push_back(player);
  }

  // One packet to each player. Nobody waits for the one before, so all go to Windows
  // together, when the loop turns next.
  void tell_all(std::string_view news) {
    try {
      for (const io::ipv4_endpoint& player : players)
        loop.spawn(tell(player, news));
    } catch (const vtr::out_of_space&) { // no memory: the rest will hear the next news
    }
  }
  vtr::task<void> tell(io::ipv4_endpoint player, std::string_view news) {
    try {
      if (vtr::lease packet = packet_of(packets, news))
        (void)co_await socket.send_to(std::move(packet), player);
    } catch (const vtr::failure& e) {
      std::printf("a player: %s\n", e.what());
    }
  }
};

// A player moves once, and waits a second for the news.
vtr::task<void> play(vtr::exec::executor& loop, iocp::port& port, io::ipv4_endpoint server,
                     vtr::buffer_pool& packets, int& heard) {
  auto socket = iocp::udp_socket::bind(port, this_machine);
  (void)co_await socket.send_to(packet_of(packets, "left"), server);
  io::cancel_source late;
  const vtr::exec::executor::deadline second(loop, late, loop.now() + vtr::time::seconds(1));
  const auto news = co_await socket.receive_from(packets.try_acquire(), late.token());
  if (news.status)
    ++heard;
}

vtr::task<void> evening(iocp::port& port, rio::engine& engine, game& g) {
  int heard = 0;
  for (int i = 0; i < most_players; ++i)
    g.loop.spawn(play(g.loop, port, g.socket.local_endpoint(), g.packets, heard));
  (void)co_await g.loop.sleep_for(vtr::time::milliseconds(100));
  std::printf("%zu players moved\n", g.players.size());

  const auto before = engine.stats().commits;
  g.tell_all("the dragon wakes");
  (void)co_await g.loop.sleep_for(vtr::time::milliseconds(100));
  std::printf("%d of them heard the news, handed to Windows in %d call(s)\n", heard,
              static_cast<int>(engine.stats().commits - before));
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  // No buffers of its own: those are for TCP.
  rio::engine engine(port, {.buffer_size = 0, .close_wait = vtr::time::seconds(1)});

  game g{loop, rio::udp_socket::bind(engine, this_machine,
                                     {.receives = 128, // packets that may come between two turns
                                      .receive_size = 256,   // the longest of them
                                      .sends = most_players, // under way at once
                                      .send_size = 256})};
  io::cancel_source stop;
  loop.spawn(g.listen(stop.token()));
  vtr::exec::run(loop, evening(port, engine, g), port);

  stop.request_cancel();
  vtr::exec::drain(loop, port); // until every spawned task has ended
}
```

<!-- output: examples/rio_first.out -->
```text
32 players moved
32 of them heard the news, handed to Windows in 1 call(s)
```

- **The `engine`** is the part that belongs to Registered I/O: one queue for all its
  sockets, served by the same `port` and `loop` as everything else in the program. If
  `port`, `loop`, `spawn` and `drain` are new to you, [`iocp`'s guide](../iocp/USAGE.md)
  introduces them. The loop turns: it lets each coroutine that has something to do run
  until it waits, tells Windows what they asked for, takes what has come, and sleeps when
  there is nothing.
- **`receives` is how many empty buffers Windows has.** The socket keeps that many with it
  all the time. A packet is copied out of its buffer into yours, and the buffer goes back
  when the loop turns next. So a packet that you keep takes no place from the next one.
- **The sends go out together.** `send_to` puts a packet in the queue, and the loop hands
  over the whole queue before it sleeps. Nothing has to be called for that, but the sends
  must not wait for one another: a loop that says `co_await socket.send_to(...)` for one
  player after the other makes a call for each. That is why `tell_all` spawns them.
- **`sends` is how many may be on their way at once.** One more ends at once, with
  `io::error::no_buffer_space` in its status. Here that player hears the next news.
- **`tell` copies the text before it first waits**, so `news` may be gone when `tell_all`
  returns.
- **What a program expects comes as a value,** in the `status`: after `stop` it holds
  `io::error::canceled`, and when `sends` were too few `no_buffer_space`. What it does not
  expect throws a `vtr::failure`: a packet larger than `send_size`, a closed socket, or an
  error of Windows'. No memory for a coroutine is a `vtr::out_of_space`, which is a
  `vtr::failure` as well.
- **A player is an address,** and `io::format(player, text)` writes it into a
  `char text[32] = {}`. It is not a player for good: Windows may give the port of one that
  has left to the next.
- **A packet may get lost, as with any UDP.** A completed send says that Windows has it,
  not that the player does.

Link `vtr::rio`, `vtr::executor` and `vtr::pools`.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Make room for the burst

How many receives are enough? As many packets as can come between two turns of the loop. If
100,000 come in a second and your slowest coroutine runs for 5 ms, that is 500, and more
when they come in bursts. A hundred packets at once, at three sockets:

<!-- example: examples/rio_bursts.cpp#depth -->
```cpp
for (const std::uint32_t receives : {10u, 50u, 128u}) {
  auto to = rio::udp_socket::bind(
      engine, this_machine,
      {.receives = receives, .receive_size = 256, .sends = 1, .send_size = 256});
  const int count = co_await arrived(loop, from, to, packets);
  std::printf("%3u receives: %3d of %d arrived, ran dry %d time(s), %6zu bytes locked\n",
              receives, count, burst, static_cast<int>(to.stats().dry), to.locked_bytes());
}
```

<!-- output: examples/rio_bursts.out -->
```text
 10 receives:  10 of 100 arrived, ran dry 1 time(s),   3584 bytes locked
 50 receives:  50 of 100 arrived, ran dry 1 time(s),  16384 bytes locked
128 receives: 100 of 100 arrived, ran dry 0 time(s),  41344 bytes locked
iocp's socket: 100 of 100 arrived
```

The second half of a burst that meets half the receives is gone, and Windows tells nobody
how much that was. `stats().dry` counts the times when every receive was used up. When it
is not 0, packets may have been lost here: a hundred at a socket with a hundred receives
count, too, and all arrive. **Double `receives` until it stays at 0.** `SO_RCVBUF`, which
makes an ordinary socket's buffer larger, does nothing here.

Room costs memory that Windows keeps in RAM: `receive_size` and 64 bytes for each receive,
and `send_size` and 128 bytes for each send, each size rounded up to 64. For packets of
1,200 bytes, 1,000 receives are 1.3 MB.

No depth is safe for good. We sent 200,000 packets a second in bursts of 32 to a program
that only received, with Windows' own calls and not through this library. 128 receives lost
1%, and 512 lost none in most runs but 5% in one. An ordinary socket with a buffer of 4 MiB
lost none, and its program took about twenty times as many processor cycles for each packet
([README](README.md#benchmarks)). The table at the top is another measurement: sending
counts there, too.

## Send one large thing as many packets

A batch is many packets, to anyone, of any size. There is a second saving, for one player
who gets a lot: give Windows one buffer, and it cuts the buffer into packets of one size.
That is called segmentation, and is not a batch: it is one send. It needs one place in
`sends`, and `send_size` must hold all of it. Every place in `sends` then takes that much
RAM, so give large things a socket of their own; one engine serves several.

<!-- example: examples/rio_segments.cpp#cut -->
```cpp
constexpr std::uint16_t packet_size = 1'200;
constexpr std::size_t piece = packet_size - 1; // of the map, behind its number

// Lays the map out as it goes over the wire: each packet begins with its number.
void lay_out(std::span<const std::byte> map, vtr::lease& out) {
  for (std::uint8_t number = 0; !map.empty(); ++number) {
    const std::size_t size = std::min(piece, map.size());
    const auto packet = out.append(static_cast<std::uint32_t>(1 + size));
    packet[0] = std::byte{number};
    std::memcpy(packet.data() + 1, map.data(), size);
    map = map.subspan(size);
  }
}

vtr::task<bool> send_map(rio::udp_socket& from, io::ipv4_endpoint to,
                         std::span<const std::byte> map, vtr::lease out) {
  if (out.tailroom() < map.size() + map.size() / piece + 1)
    co_return false; // out of memory, or a buffer that is too small
  lay_out(map, out);
  const auto sent = co_await from.send_segments(std::move(out), to, packet_size);
  co_return sent.status.has_value();
}
```

<!-- output: examples/rio_segments.out -->
```text
1 send(s), 26 packets, and the map is whole
```

Windows cuts, and adds nothing. Packets can get lost or arrive in another order, so each
has to say which one it is, and the program lays the numbers out where the packets will
begin. One byte is enough for 256 packets. The last packet is shorter when the bytes do not
divide. The largest send that we have tried is one of 38,400 bytes. What the player does
with the packets is in [`rio_segments.cpp`](examples/rio_segments.cpp), but for asking
again for one that is lost.

Both savings go together: one such send for each player, spawned as in `tell_all`, are one
call.

## Know what it costs

A server that answers a thousand packets with their own bytes:

<!-- example: examples/rio_cost.cpp#answer -->
```cpp
// Answers each packet with its own bytes, for `rounds` packets.
vtr::task<void> answer(std::allocator_arg_t, frames&, rio::udp_socket& socket,
                       vtr::buffer_pool& packets) {
  try {
    for (int i = 0; i < rounds; ++i) {
      vtr::lease packet = packets.try_acquire();
      if (!packet)
        co_return;
      auto got = co_await socket.receive_from(std::move(packet));
      if (!got.status)
        co_return;
      const auto sent = co_await socket.send_to(std::move(got.buffer), got.status->source);
      if (!sent.status)
        co_return;
    }
  } catch (const vtr::failure& e) {
    std::printf("the server: %s\n", e.what());
  }
}
```

<!-- output: examples/rio_cost.out -->
```text
the server, 1000 rounds: 1 frame(s), the largest 464 bytes
the socket object:       40 bytes
locked in RAM for it:    53248 bytes
```

- **Where does it allocate?** When the socket is made: all its buffers at once, locked in
  RAM. A receive or a send itself allocates nothing. It waits in the frame of the
  coroutine that asked for it. But a batch as in `tell_all` takes two frames for each
  packet, one for `tell` and one for `spawn`, from vtr's pool, and gives them back when
  the packet is out.
- **How large is the coroutine?** 464 bytes for this server, once.
- **Is error handling simple?** One `catch` for each coroutine that you spawn. After a
  packet that was too large, or an error of Windows', the socket goes on.

## And TCP?

`rio::tcp_stream` is a TCP connection over Registered I/O. It is made from one of `iocp`'s
whose socket was opened for it, with `{.registered_io = true}` for `connect` or for the
listener, on an engine whose `buffer_size` is not 0:

<!-- example: examples/rio_echo.cpp#tcp -->
```cpp
// Sends back what it gets. A read brings one of the engine's buffers, so the answer is sent
// from where the question arrived.
vtr::task<void> echo(vtr::rio::engine& on, vtr::iocp::tcp_stream accepted) {
  try {
    auto stream = vtr::rio::tcp_stream::adopt(on, std::move(accepted));
    if (!stream)
      co_return; // beyond the engine's limits: the connection is closed
    for (;;) {
      const auto got = co_await stream->read();
      if (!got || got->empty()) // no buffer, or the other end has said all
        co_return;
      const auto sent = co_await stream->write(got->bytes());
      if (!sent)
        co_return;
    }
  } catch (const std::exception&) { // the other end broke off, or no memory
  }
}
```

[`rio_echo.cpp`](examples/rio_echo.cpp) is a whole program. Take it only when you have
measured that you need it. With small questions and answers it saved 11% to 20% against
`iocp`, and with large transfers next to nothing. In return, closing is harder: Windows
breaks a registered connection off when it is closed before the other end has closed too,
so the engine keeps it for up to `close_wait`. The [README](README.md#closing) has the
whole of it.

## When it goes wrong

- **Packets are missing.** Look at `stats().dry` first. Then at the `status` of your sends,
  where `no_buffer_space` says that `sends` is too small.
- **A packet arrives cut short.** It was longer than `receive_size`, and
  `status->truncated` says so.
- **`message too long`**, thrown by a send: the packet is larger than `send_size`.
- **`vtr::out_of_space` from `bind`**: Windows refused to lock so much memory, or the
  engine's own limit did, `engine_options::locked_bytes`. `engine.last_refusal()` says
  which.
- **The program does not end.** A coroutine still waits for a packet. Give each
  `receive_from` a token, and cancel it before `drain`.
- **A client's machine says that nobody listens there.** You do not hear of that, for a
  server would hear of all its former clients. `{.report_unreachable = true}`, the last
  argument of `bind`, turns it on.

## Testing your program

`receive_from` and `send_to` are the same for `rio`'s sockets, for `iocp`'s, and for the
simulated ones of [`vtr::simulation`](../../../libraries/io/simulation/README.md). Write
the part of your server that uses only these two as a template over `io::datagram_socket`,
and a test on Linux can lose, delay and reorder its packets, in no time at all.
`send_segments` and `stats` are `rio`'s alone. What a simulated test cannot show is a burst
that is too long. For that, send one on `127.0.0.1` as `rio_bursts.cpp` does, and look at
`dry`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to try. Its tests ran on one Windows 11 machine, over loopback only: what it
saves on a real network card is not known, and that is what a finished one would have
first.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `loop.spawn(tell(player, news));` breaks 1: a batch takes a coroutine for each packet,
  though none of them has anything to wait for. Wanted:
  `co_await socket.send_batch(packets);`.
- `rio::engine engine(port, {.buffer_size = 0, .close_wait = vtr::time::seconds(1)});`
  breaks 1: a program with UDP alone has to give two numbers that are for TCP. Wanted:
  `rio::engine engine(port);`.
- "A datagram without a posted receive is lost, and nobody counts it" breaks 3: the program
  guesses the depth, and it stays as it is until the socket is made again. Wanted: receives
  that grow when `dry` does, up to a limit.
- "Receiving several datagrams coalesced into one buffer" breaks 3: Windows can do for
  receives what it does for a cut send, and it is not known whether it does so here.
  Wanted: a measurement on a network card.
