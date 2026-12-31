// The flow steering classifier (vtr/net/steering.hpp), which reads every received frame of
// a multiqueue composition before any stack does. Byte 0 is the core count (1 to 16); the
// rest is a frame, taken as is, once for each rule: flow_steering and receive_spread. The
// classifier must not read outside it, must name a core below the count, and must give the
// same answer twice. A TCP or UDP frame to us and the ICMP error quoting our answer to it
// (built here from the same ports and addresses) must go to the same core. And the frame's
// bytes hash under receive_spread, in either length of address, as they do the plain way.
#include "../tests/plain_toeplitz.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <vtr/net/receive_spread.hpp>
#include <vtr/net/steering.hpp>

using namespace vtr;

namespace {
void require(bool ok) {
  if (!ok)
    std::abort();
}

// For an IPv4 TCP or UDP frame without options: the ICMP unreachable that quotes the
// datagram we would send back on the flow. Empty when the frame is not one.
std::vector<std::byte> quoting_error(std::span<const std::byte> f) {
  if (f.size() < 14 + 20 + 4 || f[12] != std::byte{0x08} || f[13] != std::byte{0x00} ||
      f[14] != std::byte{0x45} || (f[23] != std::byte{6} && f[23] != std::byte{17}) ||
      ((std::to_integer<unsigned>(f[20]) << 8 | std::to_integer<unsigned>(f[21])) & 0x3fff) != 0)
    return {};
  std::vector<std::byte> e(14 + 20 + 8 + 20 + 8, std::byte{0});
  std::memcpy(e.data(), f.data(), 14);
  e[14] = std::byte{0x45};
  e[23] = std::byte{1};                         // ICMP
  std::memcpy(e.data() + 26, f.data() + 26, 8); // their address, then ours
  e[34] = std::byte{3};                         // unreachable
  std::byte* q = e.data() + 42;                 // the quoted datagram: ours, back to them
  q[0] = std::byte{0x45};
  q[9] = f[23];
  std::memcpy(q + 12, f.data() + 30, 4); // source: us
  std::memcpy(q + 16, f.data() + 26, 4); // destination: them
  std::memcpy(q + 20, f.data() + 36, 2); // our port
  std::memcpy(q + 22, f.data() + 34, 2); // theirs
  return e;
}

template <class Rule>
void steer_by(const Rule& rule, const std::vector<std::byte>& frame) {
  const auto r = net::steer(rule, frame);
  require(r.to != net::steer_to::owner || r.core < steered_cores(rule));
  const auto again = net::steer(rule, frame);
  require(again.to == r.to && again.core == r.core);
  if (r.to == net::steer_to::owner) {
    const auto e = quoting_error(frame);
    if (!e.empty()) {
      const auto q = net::steer(rule, e);
      require(q.to == net::steer_to::owner && q.core == r.core);
    }
  }
}

// `alen` bytes of each address and the two ports, from the front of `of`.
void hash_both_ways(const net::receive_spread& rule, const std::vector<std::byte>& of,
                    std::size_t alen) {
  const std::size_t length = 2 * alen + 4;
  if (of.size() < length)
    return;
  const auto port = [&](std::size_t at) {
    return static_cast<std::uint16_t>(std::to_integer<unsigned>(of[at]) << 8 |
                                      std::to_integer<unsigned>(of[at + 1]));
  };
  require(rule.hash(of.data(), of.data() + alen, alen, port(2 * alen), port(2 * alen + 2)) ==
          net::testing::plain_toeplitz(rule.key(), std::span(of).first(length)));
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  const auto cores = static_cast<std::uint16_t>(1 + data[0] % 16);
  // A copy of exactly the frame's bytes, so a read past it is out of bounds for ASan.
  std::vector<std::byte> frame(size - 1);
  if (!frame.empty())
    std::memcpy(frame.data(), data + 1, frame.size());
  steer_by(net::flow_steering{.key = random::key{0x5eed, 0xf00d}, .cores = cores}, frame);

  net::receive_spread::key_type key;
  for (std::size_t i = 0; i < key.size(); ++i)
    key[i] = static_cast<std::byte>(i * 73 + 41); // no two parts of it alike
  const net::receive_spread spread(key, cores);
  steer_by(spread, frame);
  hash_both_ways(spread, frame, 4);
  hash_both_ways(spread, frame, 16);
  return 0;
}
