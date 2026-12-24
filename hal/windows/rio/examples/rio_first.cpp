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
