# rio: many UDP packets, few calls to Windows

A game server hears from all its players at about the same time, sixty times a second, and
answers each of them. With an ordinary socket every packet is a call into Windows, on the
way in and on the way out. Windows' Registered I/O takes them by the batch: a program
leaves empty buffers with Windows, which fills them as packets arrive, and puts a whole
round of answers in a queue that one call hands over. In plain C++ that is a completion
queue, registered memory, offsets and a rule for every step. Here it is a UDP socket.

**What it saves is the processor's time for receiving.** 100,000 packets of 1,200 bytes a
second, in bursts of 32, on a Ryzen 9 5950X. These are the processor cycles that the
server's thread took for each packet:

| | receives | receives and answers |
|---|---|---|
| `recvfrom` and `sendto`, which block | 2,700 | 21,100 |
| a socket on a completion port ([`iocp`](../iocp/USAGE.md)), one receive waiting | 2,900 | 21,800 |
| `rio` | 700 | 19,600 |

So a server that mostly listens, for measurements or log lines, takes a quarter of the
cycles. One that answers every packet saves only a tenth at most: a send costs far more
than a receive, and putting many in one call takes away only the call.

**It is not faster than blocking calls.** Sending a packet and receiving it, both on one
thread, took 5.3 µs with `recvfrom` and `sendto`, and 5.6 with `rio`. The blocking calls
had it easy: each burst was read after all of it was sent, so none ever waited. When
Windows cuts one large send into a burst, it was 2.8 and 2.5.

What blocking calls cannot do is wait for many things at once. Here one thread serves any
number of sockets, connections, files and time limits, as it does with `iocp`.

All of this is over loopback: both ends are on one machine, and Windows delivers a packet
while it is being sent, which makes sends look dear. We have not measured a real network
card. The [README](README.md#benchmarks) has the numbers in full.

**Do you need it?**

- **Not for a few thousand packets a second.** An ordinary socket is simpler, and it is
  the safer one: Windows keeps what you have not read in a buffer that can be made large.
  Here, what finds no empty buffer is lost. [`iocp`](../iocp/USAGE.md) has such a socket,
  used the same way, and so have Winsock and
  [Asio](https://think-async.com/Asio/).
- **Not for one socket that has a thread to itself,** if that thread keeps up. Take
  `recvfrom` and `sendto`.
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
#include <span>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/rio/datagram.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;
namespace rio = vtr::rio;

namespace {

constexpr io::ipv4_endpoint this_machine{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr int most_players = 32;
constexpr int most_tickets = 64; // on their way at once
constexpr vtr::time::duration longest_silence = vtr::time::seconds(10);

// What every packet begins with. A player sends 0 at first, and then the ticket it was given.
using ticket = std::uint64_t;

vtr::lease packet_of(vtr::buffer_pool& packets, std::span<const std::byte> bytes) {
  vtr::lease packet = packets.try_acquire();
  if (packet)
    std::ranges::copy(bytes, packet.append(static_cast<std::uint32_t>(bytes.size())).begin());
  return packet;
}
vtr::lease packet_of(vtr::buffer_pool& packets, const ticket& number) {
  return packet_of(packets, std::as_bytes(std::span(&number, 1)));
}

struct player {
  io::ipv4_endpoint at;
  vtr::time::instant heard; // its last move
};

struct game {
  vtr::exec::executor& loop;
  rio::udp_socket socket;
  vtr::random::key secret;
  vtr::paged_buffer_pool<> packets{256};
  std::vector<player> players{};
  int tickets_out = 0; // on their way

  // Takes the moves as they come, until `stop`.
  vtr::task<void> listen(io::cancel_token stop) {
    while (!stop.requested()) {
      bool failed = true;
      try {
        if (vtr::lease packet = packets.try_acquire()) {
          const auto move = co_await socket.receive_from(std::move(packet), stop);
          failed = false; // a packet, `stop`, or word of one packet that did not arrive
          if (move.status)
            hear(move.status->source, move.buffer.bytes());
        }
      } catch (const std::exception& e) { // a vtr::failure, or no memory for a player
        std::printf("a move: %s\n", e.what());
      }
      if (failed) // never ask again at once
        (void)co_await loop.sleep_for(vtr::time::milliseconds(10), stop);
    }
  }

  // Anybody can write another's address on a packet. Only who gets the packets sent to an
  // address can know its ticket, and the server remembers nobody before it has seen that.
  ticket ticket_for(io::ipv4_endpoint from) const {
    const std::uint64_t address[] = {std::uint64_t{from.address().value} << 16 | from.port()};
    return vtr::random::siphash24_words(secret, address);
  }
  void hear(io::ipv4_endpoint from, std::span<const std::byte> packet) {
    ticket shown = 0;
    if (packet.size() < sizeof shown) // nor is an answer ever longer than the question
      return;
    std::memcpy(&shown, packet.data(), sizeof shown);
    if (shown != ticket_for(from)) {
      if (tickets_out < most_tickets) // the others ask again, and the news keeps its places
        loop.spawn(give_ticket(from));
      return;
    }
    const auto known = std::ranges::find(players, from, &player::at);
    if (known != players.end())
      known->heard = loop.now();
    else if (players.size() < most_players)
      players.push_back({from, loop.now()});
  }
  vtr::task<void> give_ticket(io::ipv4_endpoint to) {
    ++tickets_out;
    try {
      if (vtr::lease packet = packet_of(packets, ticket_for(to)))
        (void)co_await socket.send_to(std::move(packet), to);
    } catch (const vtr::failure& e) {
      std::printf("a ticket: %s\n", e.what());
    }
    --tickets_out;
  }

  // One packet to each player. Nobody waits for the one before, so all go to Windows
  // together, when the loop turns next.
  void tell_all(std::span<const std::byte> news) {
    std::erase_if(players, [&](const player& p) { return loop.now() - p.heard > longest_silence; });
    try {
      for (const player& p : players)
        loop.spawn(tell(p.at, news));
    } catch (const vtr::out_of_space&) { // no memory: the rest will hear the next news
    }
  }
  vtr::task<void> tell(io::ipv4_endpoint to, std::span<const std::byte> bytes) {
    try {
      if (vtr::lease packet = packet_of(packets, bytes))
        (void)co_await socket.send_to(std::move(packet), to);
    } catch (const vtr::failure& e) {
      std::printf("a player: %s\n", e.what());
    }
  }
};

// A player asks for a ticket, moves once, and waits a second for the news.
vtr::task<void> play(vtr::exec::executor& loop, iocp::port& port, io::ipv4_endpoint server,
                     vtr::buffer_pool& packets, int& heard) {
  auto socket = iocp::udp_socket::bind(port, this_machine);
  io::cancel_source late;
  const vtr::exec::executor::deadline second(loop, late, loop.now() + vtr::time::seconds(1));
  (void)co_await socket.send_to(packet_of(packets, ticket{0}), server);
  auto mine = co_await socket.receive_from(packets.try_acquire(), late.token());
  if (!mine.status)
    co_return;
  (void)co_await socket.send_to(std::move(mine.buffer), server); // and here the move would follow
  const auto news = co_await socket.receive_from(packets.try_acquire(), late.token());
  if (news.status)
    ++heard;
}

vtr::task<void> evening(iocp::port& port, rio::engine& engine, game& g) {
  auto stranger = iocp::udp_socket::bind(port, this_machine); // sends, and never listens
  (void)co_await stranger.send_to(packet_of(g.packets, ticket{1234}), g.socket.local_endpoint());
  int heard = 0;
  for (int i = 0; i < most_players; ++i)
    g.loop.spawn(play(g.loop, port, g.socket.local_endpoint(), g.packets, heard));
  (void)co_await g.loop.sleep_for(vtr::time::milliseconds(100));
  std::printf("%zu players moved\n", g.players.size());

  const auto before = engine.stats().commits;
  g.tell_all(std::as_bytes(std::span("the dragon wakes")));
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

  vtr::random::bcrypt_source windows;
  vtr::random::key secret{0, 0};
  if (!vtr::random::make_key(windows, secret)) {
    std::puts("Windows gives no random numbers");
    return 1;
  }
  game g{loop,
         rio::udp_socket::bind(engine, this_machine,
                               {.receives = 128,     // packets that may come between two turns
                                .receive_size = 256, // the longest of them
                                .sends = most_players + most_tickets, // under way at once
                                .send_size = 256}),
         secret};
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

- **A newcomer has to answer before it is a player.** Whoever sends a UDP packet can write
  another's address on it. So the server sends a number to that address, and takes only
  who brings it back. Without that, 32 forged packets would fill the game, and the news
  would go to 32 people who never asked. The number is worked out from the address and a
  secret, so nothing is kept for strangers. Who is silent for ten seconds is dropped. It
  proves an address and hides nothing: that takes encryption.
- **A player that hears nothing asks again.** This one does not, for the sake of brevity.
- **The `engine`** is the part that belongs to Registered I/O: one queue for all its
  sockets, served by the same `port` and `loop` as everything else in the program. If
  `port`, `loop`, `spawn` and `drain` are new to you, [`iocp`'s guide](../iocp/USAGE.md)
  introduces them. The loop turns: it lets each coroutine that has something to do run
  until it waits, tells Windows what they asked for, takes what has come, and sleeps when
  there is nothing.
- **`receives` is how many empty buffers Windows has.** The socket keeps that many with it
  all the time. A packet is copied out of its buffer into yours, and the buffer goes back
  when the loop turns next. So a packet that you keep takes no place from the next one.
- **Here, many waiting receives are right.** They are all the room that the socket has, and
  they are cheap: the table at the top was measured with 512 of them. With `iocp` it is the
  other way round. There the socket has a buffer of its own, and 32 receives waiting took
  6,800 cycles for each packet, where one took 2,900.
- **The sends go out together.** `send_to` puts a packet in the queue, and the loop hands
  over the whole queue before it sleeps. Nothing has to be called for that, but the sends
  must not wait for one another: a loop that says `co_await socket.send_to(...)` for one
  player after the other makes a call for each. That is why `tell_all` spawns them.
- **`sends` is how many may be on their way at once.** One more ends at once, with
  `io::error::no_buffer_space` in its status. Here that player hears the next news. The
  tickets may take 64 places and no more, so that a crowd of strangers cannot take those
  of the news.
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

Link `vtr::rio`, `vtr::executor`, `vtr::pools` and, for the secret,
[`vtr::random-windows`](../random-windows/USAGE.md).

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
([README](README.md#benchmarks)). `iocp`'s socket has no option for such a buffer yet, so
ask Winsock, right after `bind`:

<!-- example: examples/rio_bursts.cpp#room -->
```cpp
auto ordinary = iocp::udp_socket::bind(port, this_machine);
const int room = 4 << 20; // bytes
if (::setsockopt(static_cast<SOCKET>(ordinary.socket()), SOL_SOCKET, SO_RCVBUF,
                 reinterpret_cast<const char*>(&room), sizeof room) != 0)
  std::puts("the buffer stays as it is");
```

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
vtr::task<void> answer(std::allocator_arg_t, frames&, vtr::exec::executor& loop,
                       rio::udp_socket& socket, vtr::buffer_pool& packets) {
  for (int i = 0; i < rounds; ++i) {
    bool failed = true;
    try {
      if (vtr::lease packet = packets.try_acquire()) {
        auto got = co_await socket.receive_from(std::move(packet));
        failed = false;
        if (got.status)
          (void)co_await socket.send_to(std::move(got.buffer), got.status->source);
      }
    } catch (const vtr::failure& e) { // the next packet is another chance
      std::printf("the server: %s\n", e.what());
    }
    if (failed) // to receive: never ask again at once
      (void)co_await loop.sleep_for(vtr::time::milliseconds(10));
  }
}
```

<!-- output: examples/rio_cost.out -->
```text
the server, 1000 rounds: 1 frame(s), the largest 432 bytes
the socket object:       40 bytes
locked in RAM for it:    53248 bytes
```

- **Where does it allocate?** When the socket is made: all its buffers at once, locked in
  RAM. A receive or a send itself allocates nothing. It waits in the frame of the
  coroutine that asked for it. But a batch as in `tell_all` takes two frames for each
  packet, one for `tell` and one for `spawn`, from vtr's pool, and gives them back when
  the packet is out.
- **How large is the coroutine?** 432 bytes for this server, once.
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

A write goes to Windows when the loop next polls the engine, one call for all that the
stream wrote until then. With `io::flush` ([more, write or
flush](../../../libraries/io/async-io/USAGE.md#say-whether-more-is-coming)) it goes before
the call returns, so it leaves although a long computation follows at once. But a stream
has only `stream_options::sends` sends under way, two unless you say more: a flush behind
those goes when one of them ends.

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
  argument of `bind`, turns it on. A `receive_from` then ends with `connection_refused` for
  each such word, whoever it was about. Ask for the next packet at once, as `listen` does:
  a pause there would let the others wait.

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

- `loop.spawn(tell(p.at, news));` breaks 1: a batch takes a coroutine for each packet,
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
