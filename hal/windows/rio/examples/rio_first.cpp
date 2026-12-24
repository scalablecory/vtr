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
