#include <vtr/bench/bench.hpp>
#include <vtr/udp/packet.hpp>
#include <vtr/udp/udp.hpp>

#include <array>
#include <cstring>

using namespace vtr;

namespace {
const auto src = io::ipv4_address::from_octets(10, 0, 0, 1);
const auto dst = io::ipv4_address::from_octets(10, 0, 0, 2);
} // namespace

BENCHMARK("udp: finish 512 B datagram", n) {
  static std::byte seg[udp::header_size + 512]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    udp::finish(seg, 5353, 5353, src, dst);
    bench::do_not_optimize(seg);
  }
}

BENCHMARK("udp: parse and verify 512 B datagram", n) {
  static std::byte seg[udp::header_size + 512]{};
  udp::finish(seg, 5353, 5353, src, dst);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(seg);
    auto p = udp::parse(seg, src, dst, true);
    bench::do_not_optimize(p);
  }
}

namespace {
constexpr io::ipv4_endpoint from{io::ipv4_address::from_octets(10, 0, 0, 1), 40000},
    to{io::ipv4_address::from_octets(10, 0, 0, 2), 5004};
constexpr std::size_t headers = ip::header_size + udp::header_size;
std::array<std::byte, 1472> frame_data{}; // what fits an Ethernet frame
std::array<std::byte, headers + 1472> packet{};
} // namespace

// The whole packet from data that lies elsewhere, and the same with a copy and then the sum.
BENCHMARK("udp: write_packet, 1472 B", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(frame_data);
    auto sent = udp::write_packet(packet, from, to, frame_data);
    bench::do_not_optimize(sent);
    bench::do_not_optimize(packet);
  }
}

BENCHMARK("udp: write_packet after a copy, 1472 B", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(frame_data);
    std::memcpy(packet.data() + headers, frame_data.data(), frame_data.size());
    bench::do_not_optimize(packet);
    auto sent = udp::write_packet(packet, from, to, std::span(packet).subspan(headers));
    bench::do_not_optimize(sent);
    bench::do_not_optimize(packet);
  }
}

BENCHMARK("udp: write_headers, 1472 B", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(frame_data);
    auto sent = udp::write_headers(packet, from, to, frame_data);
    bench::do_not_optimize(sent);
    bench::do_not_optimize(packet);
  }
}

VTR_BENCH_MAIN
