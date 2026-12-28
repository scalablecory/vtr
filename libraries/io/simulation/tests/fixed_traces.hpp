// A small run on each simulated device, and the hash of its trace. Every test in the tree that
// names a seed relies on the draws that a seed gives; simulation_story_test keeps these hashes,
// so that a change to the draws fails there by name, and not in some other library.
#pragma once

#include <cstdint>
#include <cstring>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace fixed_traces {

using vtr::lease;
using vtr::task;
using vtr::time::milliseconds;
using pool = vtr::fixed_buffer_pool<256, 64>;

inline lease message(pool& from, int number) {
  lease paper = from.try_acquire();
  std::memset(paper.append(static_cast<std::uint32_t>(20 + number)).data(), number, 20);
  return paper;
}

// Sends 30 messages, `each` at a time, and turns the world until nothing happens any more. What
// waits then is told to stop.
template <class Send, class Receive>
std::uint64_t traced(vtr::sim::world& world, vtr::io::cancel_source& stop, Send send,
                     Receive receive) {
  for (int i = 0; i < 8; ++i)
    (void)vtr::start_detached(receive(stop.token()));
  for (int i = 0; i < 30; ++i)
    (void)vtr::start_detached(send(i));
  while (world.pending_events() != 0)
    world.wait(vtr::time::instant::max());
  const std::uint64_t hash =
      world.trace_hash() ^ world.random().next() ^ static_cast<std::uint64_t>(world.now().ns);
  stop.request_cancel();
  while (world.pending_events() != 0)
    world.wait(vtr::time::instant::max());
  return hash;
}

inline task<void> send_to(vtr::sim::datagram_socket& from, lease paper, vtr::io::ipv4_endpoint to) {
  (void)co_await from.send_to(std::move(paper), to);
}
inline task<void> take_datagrams(vtr::sim::datagram_socket& to, pool& buffers,
                                 vtr::io::cancel_token token) {
  while ((co_await to.receive_from(buffers.try_acquire(), token)).status)
    ;
}
inline task<void> transmit(vtr::sim::packet_port& from, lease paper) {
  (void)from.try_transmit(std::move(paper));
  co_return;
}
inline task<void> take_frames(vtr::sim::packet_port& to, pool& buffers,
                              vtr::io::cancel_token token) {
  while ((co_await to.receive(buffers.try_acquire(), token)).status)
    ;
}
inline task<void> write(vtr::sim::stream& out, lease paper) {
  (void)co_await out.write(std::move(paper));
}
inline task<void> read_all(vtr::sim::stream& in, pool& buffers, vtr::io::cancel_token token) {
  for (;;) {
    const auto got = co_await in.read(buffers.try_acquire(), token);
    if (!got.status || *got.status == 0)
      co_return;
  }
}

inline std::uint64_t datagrams(vtr::sim::world& world, bool foul) {
  pool buffers;
  vtr::sim::io_backend devices(world);
  vtr::sim::datagram_config config{.latency = milliseconds(3)};
  if (foul)
    config = {.latency = milliseconds(3), .jitter = milliseconds(9), .loss = 0.2, .duplicate = 0.2};
  vtr::sim::datagram_network net(devices, config);
  const auto at = [](std::uint8_t machine) {
    return vtr::io::ipv4_endpoint{vtr::io::ipv4_address::from_octets(10, 0, 0, machine), 9};
  };
  auto from = vtr::sim::datagram_socket::bind(net, at(1));
  auto to = vtr::sim::datagram_socket::bind(net, at(2));
  vtr::io::cancel_source stop;
  return traced(
      world, stop, [&](int i) { return send_to(from, message(buffers, i), at(2)); },
      [&](vtr::io::cancel_token token) { return take_datagrams(to, buffers, token); });
}

inline std::uint64_t frames(vtr::sim::world& world, bool foul) {
  pool buffers;
  vtr::sim::io_backend devices(world);
  vtr::sim::link_config config{.latency = milliseconds(3)};
  if (foul)
    config = {.latency = milliseconds(3),
              .jitter = milliseconds(9),
              .loss = 0.2,
              .duplicate = 0.2,
              .corrupt = 0.2};
  vtr::sim::ethernet_segment cable(devices, config);
  vtr::sim::packet_port one(cable, {{2, 0, 0, 0, 0, 1}}), two(cable, {{2, 0, 0, 0, 0, 2}}),
      three(cable, {{2, 0, 0, 0, 0, 3}});
  vtr::io::cancel_source stop;
  return traced(
      world, stop, [&](int i) { return transmit(i % 2 != 0 ? one : two, message(buffers, i)); },
      [&](vtr::io::cancel_token token) { return take_frames(three, buffers, token); });
}

inline std::uint64_t bytes(vtr::sim::world& world, bool foul) {
  pool buffers;
  vtr::sim::io_backend devices(world);
  vtr::sim::stream_config config{.latency = milliseconds(3)};
  if (foul)
    config = {.latency = milliseconds(3), .max_chunk = 7, .partial_write = 0.5};
  auto [from, to] = vtr::sim::make_stream_pair(devices, config);
  vtr::io::cancel_source stop;
  return traced(
      world, stop, [&, &out = from](int i) { return write(out, message(buffers, i)); },
      [&, &in = to](vtr::io::cancel_token token) { return read_all(in, buffers, token); });
}

using run = std::uint64_t (*)(vtr::sim::world&, bool foul);
inline constexpr std::pair<const char*, run> runs[] = {
    {"datagrams", datagrams}, {"frames", frames}, {"bytes", bytes}};

} // namespace fixed_traces
