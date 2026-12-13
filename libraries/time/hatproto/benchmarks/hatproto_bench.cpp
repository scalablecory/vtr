// What the SPI link costs per frame: the CRC (slice-by-8 and byte at a time), the frame
// decoder on a stream of frames with idle bytes between, and an epoch payload's encode
// and decode (the per-second record).
#include <array>
#include <cstdint>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/hatproto/crc32c.hpp>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>

using namespace vtr::hatproto;

namespace {

std::array<std::byte, 1024> make_data() {
  std::array<std::byte, 1024> d{};
  for (std::size_t i = 0; i < d.size(); ++i)
    d[i] = static_cast<std::byte>(i * 131 + 7);
  return d;
}

epoch make_epoch() {
  epoch e;
  e.tai_seconds = 1'800'000'000;
  e.mode = mode::lock;
  e.edges = edge::all;
  e.member_count = 4;
  for (std::size_t i = 0; i < 4; ++i)
    e.members[i] = member{static_cast<std::uint8_t>(i), true, -1000, 70, 12345, 99, weight_one / 4};
  return e;
}

// 16 frames of `payload` bytes, each behind 16 idle bytes.
std::vector<std::byte> make_stream(std::size_t payload) {
  const auto d = make_data();
  std::vector<std::byte> s;
  std::array<std::byte, max_frame> f{};
  for (std::uint16_t i = 0; i < 16; ++i) {
    s.insert(s.end(), 16, std::byte{0});
    const auto n = encode_frame(f, frame_type::epoch, i, std::span(d).first(payload));
    s.insert(s.end(), f.begin(), f.begin() + static_cast<std::ptrdiff_t>(*n));
  }
  return s;
}

void decode_stream(const std::vector<std::byte>& s, std::uint64_t n) {
  frame_decoder d;
  for (std::uint64_t i = 0; i < n; ++i) {
    std::span<const std::byte> in(s);
    while (auto f = d.next(in))
      vtr::bench::do_not_optimize(f->seq);
  }
}

} // namespace

BENCHMARK("hatproto: crc32c slice-by-8, 1024 bytes", n) {
  static const auto d = make_data();
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(d);
    vtr::bench::do_not_optimize(crc32c(d));
  }
}

BENCHMARK("hatproto: crc32c byte at a time, 1024 bytes", n) {
  static const auto d = make_data();
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(d);
    vtr::bench::do_not_optimize(crc32c_final(crc32c_update_bytewise(crc32c_init, d)));
  }
}

BENCHMARK("hatproto: decode 16 frames of 347 bytes with idle between", n) {
  static const auto s = make_stream(epoch::fixed_size + 8 * epoch::member_size);
  decode_stream(s, n);
}

BENCHMARK("hatproto: decode 16 frames of 1024 bytes with idle between", n) {
  static const auto s = make_stream(max_payload);
  decode_stream(s, n);
}

BENCHMARK("hatproto: encode an epoch frame (4 members)", n) {
  static const epoch e = make_epoch();
  std::array<std::byte, max_frame> out{};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(e);
    vtr::bench::do_not_optimize(encode_frame(out, static_cast<std::uint16_t>(i), e));
  }
}

BENCHMARK("hatproto: decode an epoch payload (4 members)", n) {
  std::array<std::byte, max_payload> p{};
  const auto len = *encode(p, make_epoch());
  epoch e;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(p);
    vtr::bench::do_not_optimize(decode(std::span(p).first(len), e));
    vtr::bench::do_not_optimize(e);
  }
}

VTR_BENCH_MAIN
