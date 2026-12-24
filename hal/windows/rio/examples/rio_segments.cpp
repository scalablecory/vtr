// A map of 30,000 bytes for one player, in packets of 1,200: one send, which Windows cuts.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <span>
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
constexpr std::size_t map_bytes = 30'000;

// guide: cut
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
// guide: end

vtr::task<void> show(vtr::exec::executor& loop, iocp::port& port, rio::engine& engine) {
  std::vector<std::byte> map(map_bytes), received(map_bytes);
  for (std::size_t i = 0; i < map.size(); ++i)
    map[i] = static_cast<std::byte>(i * 7);

  vtr::paged_buffer_pool<> big{32'768}, packets{2'048};
  auto from = rio::udp_socket::bind(
      engine, this_machine, {.receives = 1, .receive_size = 256, .sends = 1, .send_size = 32'768});
  auto player = iocp::udp_socket::bind(port, this_machine);
  const bool sent = co_await send_map(from, player.local_endpoint(), map, big.try_acquire());

  int count = 0;
  io::cancel_source late;
  const vtr::exec::executor::deadline enough(loop, late, loop.now() + vtr::time::milliseconds(200));
  for (;;) {
    const auto got = co_await player.receive_from(packets.try_acquire(), late.token());
    if (!got.status)
      break;
    const auto packet = got.buffer.bytes();
    if (packet.empty()) // anybody may send one without a number
      continue;
    ++count;
    const std::size_t at = static_cast<std::size_t>(packet[0]) * piece;
    if (at + packet.size() - 1 <= received.size())
      std::ranges::copy(packet.subspan(1), received.begin() + static_cast<std::ptrdiff_t>(at));
  }
  std::printf("%d send(s), %d packets, and the map is %s\n",
              sent ? static_cast<int>(from.stats().sent) : 0, count,
              received == map ? "whole" : "in pieces");
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  rio::engine engine(port, {.buffer_size = 0, .close_wait = vtr::time::seconds(1)});
  vtr::exec::run(loop, show(loop, port, engine), port);
  vtr::exec::drain(loop, port);
}
