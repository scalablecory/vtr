// Contract suite for segmenting_packet_device implementations (TCP segmentation offload:
// virtio-net with HOST_TSO, the Linux TAP with IFF_VNET_HDR, the simulator's offload port;
// review P9R-3). Each case hands the device one IPv4 or IPv6 TCP frame of several
// segments, its checksum field the pseudo-header sum over the whole length, and checks
// the frames that reach the link against what io::segmenting_packet_device promises:
// `segment_size` payload bytes each (the last shorter), the Ethernet, IP and TCP headers
// and options copied, the sequence number advanced, FIN and PSH on the last piece only,
// CWR on the first only (or a frame carrying it refused with invalid_argument),
// the IPv4 total length, identification (plus one a piece) and header checksum, the IPv6
// payload length, and each TCP checksum, all rewritten and valid.
//
// Fixture requirements: those of packet_contract.hpp, with device_type a
// segmenting_packet_device, plus
//   vtr::lease large_buffer();   // fresh, capacity >= 4096
// `capture` returns the frames as the link carries them, one piece per call (a fixture
// whose link sees the frame whole, as a TAP's kernel side does before its own GSO, cuts
// it as the kernel would and checks the device's description of it).
#pragma once

#include <array>
#include <cstring>
#include <iterator>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::io::testing {

namespace segmentation_cases {

inline std::uint16_t be16(const std::byte* p) noexcept {
  return static_cast<std::uint16_t>(std::to_integer<unsigned>(p[0]) << 8 |
                                    std::to_integer<unsigned>(p[1]));
}
inline std::uint32_t be32(const std::byte* p) noexcept {
  return std::uint32_t{be16(p)} << 16 | be16(p + 2);
}
inline void put16(std::byte* p, std::uint16_t v) noexcept {
  p[0] = std::byte(static_cast<unsigned char>(v >> 8));
  p[1] = std::byte(static_cast<unsigned char>(v));
}
inline void put32(std::byte* p, std::uint32_t v) noexcept {
  put16(p, static_cast<std::uint16_t>(v >> 16));
  put16(p + 2, static_cast<std::uint16_t>(v));
}
// The ones' complement sum of `n` bytes at `p`, added to `s` (not folded).
inline std::uint32_t sum16(std::uint32_t s, const std::byte* p, std::size_t n) noexcept {
  for (std::size_t i = 0; i + 1 < n; i += 2)
    s += be16(p + i);
  if (n & 1)
    s += std::to_integer<std::uint32_t>(p[n - 1]) << 8;
  return s;
}
inline std::uint16_t fold(std::uint32_t s) noexcept {
  while (s >> 16)
    s = (s & 0xffff) + (s >> 16);
  return static_cast<std::uint16_t>(s);
}

// A frame's shape: the family, the TCP header's length (20, or 32 with a timestamps
// option), the payload and the segment size.
struct shape {
  bool v6 = false;
  std::size_t tcp_header = 20, payload = 0;
  std::uint32_t segment = 0;
  std::uint8_t flags = 0x18; // PSH, ACK
};
inline constexpr std::size_t eth = 14;
inline std::size_t ip_len(const shape& s) noexcept { return s.v6 ? 40 : 20; }
inline std::size_t headers(const shape& s) noexcept { return eth + ip_len(s) + s.tcp_header; }
inline constexpr std::uint32_t base_seq = 0xfffff000u; // wraps within the frame
inline constexpr std::uint16_t base_id = 0xfffe;       // so does the IPv4 identification

// The pseudo-header sum of the TCP segment at `tcp` (`len` bytes) over the IP header at `ip`.
inline std::uint32_t pseudo(const std::byte* ip, bool v6, std::size_t len) noexcept {
  const std::uint32_t s = v6 ? sum16(0, ip + 8, 32) : sum16(0, ip + 12, 8);
  return s + 6u + static_cast<std::uint32_t>(len >> 16) + static_cast<std::uint32_t>(len & 0xffff);
}

// Writes the frame into `out` (the caller's lease's spare region); returns its length.
inline std::size_t make_tcp_frame(std::span<std::byte> out, mac_address src, const shape& s) {
  const std::size_t n = headers(s) + s.payload;
  std::memset(out.data(), 0, headers(s));
  for (int i = 0; i < 6; ++i) {
    out[i] = std::byte{static_cast<unsigned char>(i == 0 ? 0x02 : 0x10 + i)}; // a unicast peer
    out[6 + i] = static_cast<std::byte>(src.bytes[i]);
  }
  std::byte* ip = out.data() + eth;
  const std::size_t tcp_len = s.tcp_header + s.payload;
  if (s.v6) {
    put16(out.data() + 12, 0x86dd);
    ip[0] = std::byte{0x60};
    put16(ip + 4, static_cast<std::uint16_t>(tcp_len));
    ip[6] = std::byte{6};
    ip[7] = std::byte{64};
    ip[8] = std::byte{0xfd};
    ip[23] = std::byte{1};
    ip[24] = std::byte{0xfd};
    ip[39] = std::byte{2};
  } else {
    put16(out.data() + 12, 0x0800);
    ip[0] = std::byte{0x45};
    put16(ip + 2, static_cast<std::uint16_t>(20 + tcp_len));
    put16(ip + 4, base_id);
    ip[6] = std::byte{0x40}; // DF
    ip[8] = std::byte{64};
    ip[9] = std::byte{6};
    const std::byte a[8] = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{1},
                            std::byte{10}, std::byte{0}, std::byte{0}, std::byte{2}};
    std::memcpy(ip + 12, a, 8);
    put16(ip + 10, static_cast<std::uint16_t>(~fold(sum16(0, ip, 20))));
  }
  std::byte* tcp = ip + ip_len(s);
  put16(tcp, 40000);
  put16(tcp + 2, 80);
  put32(tcp + 4, base_seq);
  put32(tcp + 8, 0x01020304);
  tcp[12] = std::byte{static_cast<unsigned char>(s.tcp_header / 4 << 4)};
  tcp[13] = std::byte{s.flags};
  put16(tcp + 14, 0x7000);
  if (s.tcp_header == 32) { // NOP, NOP, timestamps (RFC 7323)
    tcp[20] = tcp[21] = std::byte{1};
    tcp[22] = std::byte{8};
    tcp[23] = std::byte{10};
    put32(tcp + 24, 0x11223344);
    put32(tcp + 28, 0x55667788);
  }
  for (std::size_t i = 0; i < s.payload; ++i)
    tcp[s.tcp_header + i] = std::byte(static_cast<unsigned char>(i * 7 + 3));
  // The pseudo-header sum over the whole length, folded and not complemented (transmit
  // checksum offload's partial checksum).
  put16(tcp + 16, fold(pseudo(ip, s.v6, tcp_len)));
  return n;
}

// Checks piece k (`got`, `n` bytes) against the frame `f`: its payload [off, off + len).
inline bool check_piece(const std::byte* f, const shape& s, const std::byte* got, std::size_t n,
                        std::size_t k, std::size_t off, std::size_t len, bool last) {
  const std::size_t h = headers(s), il = ip_len(s);
  if (n != h + len || std::memcmp(got, f, eth) != 0)
    return false;
  const std::byte* ip = got + eth;
  const std::byte* fip = f + eth;
  const std::size_t tcp_len = s.tcp_header + len;
  if (s.v6) {
    if (be16(ip + 4) != tcp_len || std::memcmp(ip, fip, 4) != 0 ||
        std::memcmp(ip + 6, fip + 6, 34) != 0)
      return false;
  } else {
    if (be16(ip + 2) != 20 + tcp_len || be16(ip + 4) != static_cast<std::uint16_t>(base_id + k) ||
        std::memcmp(ip + 6, fip + 6, 4) != 0 || std::memcmp(ip + 12, fip + 12, 8) != 0 ||
        ip[0] != fip[0] || fold(sum16(0, ip, 20)) != 0xffff)
      return false;
  }
  const std::byte* tcp = ip + il;
  const std::byte* ftcp = fip + il;
  auto flags = std::to_integer<std::uint8_t>(ftcp[13]);
  if (!last)
    flags = static_cast<std::uint8_t>(flags & ~0x09); // FIN, PSH on the last only
  if (k > 0)
    flags = static_cast<std::uint8_t>(flags & ~0x80); // CWR on the first only (RFC 3168 6.1.2)
  if (std::memcmp(tcp, ftcp, 4) != 0 ||
      be32(tcp + 4) != static_cast<std::uint32_t>(base_seq + off) ||
      std::memcmp(tcp + 8, ftcp + 8, 5) != 0 || std::to_integer<std::uint8_t>(tcp[13]) != flags ||
      std::memcmp(tcp + 14, ftcp + 14, 2) != 0 || std::memcmp(tcp + 18, ftcp + 18, 2) != 0 ||
      std::memcmp(tcp + 20, ftcp + 20, s.tcp_header - 20) != 0)
    return false;
  if (fold(sum16(pseudo(ip, s.v6, tcp_len), tcp, tcp_len)) != 0xffff)
    return false;
  return std::memcmp(tcp + s.tcp_header, ftcp + s.tcp_header + off, len) == 0;
}

// Hands `frame` to try_transmit_segmented: true if the device refused it with
// invalid_argument (thrown by a converted device, decision 0096 R10; the code returned by
// one not yet converted), else false with what it returned in `out`. Any other failure a
// converted device throws passes through.
template <class F>
bool refuses(F& fixture, vtr::lease frame, std::uint32_t segment, outcome<void>& out) {
  if constexpr (converted_fixture<F>) {
    bool refused = false;
    try {
      out = fixture.device().try_transmit_segmented(std::move(frame), segment);
    } catch (const vtr::invalid_argument& e) {
      refused = e.code() == error::invalid_argument;
    }
    return refused;
  } else {
    out = fixture.device().try_transmit_segmented(std::move(frame), segment);
    return !out && out.error() == error::invalid_argument;
  }
}

// Sends one frame of shape `s` and checks every piece that reaches the link.
template <class F>
vtr::task<void> send_and_check(F& f, report& r, shape s) {
  auto& d = f.device();
  auto l = f.large_buffer();
  VTR_CONTRACT(r, l.capacity() >= headers(s) + s.payload);
  if (!r.ok())
    co_return;
  const std::size_t n = make_tcp_frame(l.spare(), d.mac(), s);
  l.commit(static_cast<std::uint32_t>(n));
  std::array<std::byte, 4096> frame{};
  std::memcpy(frame.data(), l.bytes().data(), n);
  outcome<void> sent{};
  const bool refused = refuses(f, std::move(l), s.segment, sent);
  // A frame carrying CWR may be refused (virtio-net without HOST_ECN, and the TAP with it).
  if (refused && (s.flags & 0x80))
    co_return;
  VTR_CONTRACT(r, !refused && sent.has_value());
  std::size_t off = 0;
  for (std::size_t k = 0; off < s.payload && r.ok(); ++k) {
    const std::size_t len = s.payload - off < s.segment ? s.payload - off : s.segment;
    std::array<std::byte, 2048> got{};
    const std::size_t m = co_await f.capture(got);
    VTR_CONTRACT(r, m > 0);
    VTR_CONTRACT(r,
                 check_piece(frame.data(), s, got.data(), m, k, off, len, off + len == s.payload));
    off += len;
  }
}

template <class F>
vtr::task<void> capabilities(F& f, report& r) {
  const auto c = f.device().capabilities();
  VTR_CONTRACT(r, c.tso_max_frame >= 4096u);
  VTR_CONTRACT(r, c.tx_checksum_offload); // the partial checksum segmentation relies on
  co_return;
}
template <class F>
vtr::task<void> segmented_ipv4(F& f, report& r) {
  co_await send_and_check(f, r, {.payload = 2500, .segment = 1000, .flags = 0x19}); // FIN too
}
template <class F>
vtr::task<void> segmented_ipv6(F& f, report& r) {
  co_await send_and_check(f, r, {.v6 = true, .payload = 2500, .segment = 1000});
}
template <class F>
vtr::task<void> segmented_options(F& f, report& r) {
  co_await send_and_check(f, r, {.tcp_header = 32, .payload = 2400, .segment = 1188});
}
template <class F>
vtr::task<void> segmented_one_piece(F& f, report& r) {
  co_await send_and_check(f, r, {.payload = 500, .segment = 1000});
}
// CWR (with ECE, PSH, ACK): refused, or kept on the first piece only.
template <class F>
vtr::task<void> segmented_cwr(F& f, report& r) {
  co_await send_and_check(f, r, {.payload = 2100, .segment = 1000, .flags = 0xd8});
}
// A frame the device cannot segment (a UDP datagram in place of the TCP segment) is
// refused with invalid_argument, and the device then segments the next one.
template <class F>
vtr::task<void> segmented_refuses(F& fixture, report& rep) {
  const shape s{.payload = 2500, .segment = 1000};
  auto frame = fixture.large_buffer();
  VTR_CONTRACT(rep, frame.capacity() >= headers(s) + s.payload);
  frame.commit(
      static_cast<std::uint32_t>(make_tcp_frame(frame.spare(), fixture.device().mac(), s)));
  frame.bytes()[eth + 9] = std::byte{17}; // IPv4 protocol: UDP
  outcome<void> sent{};
  VTR_CONTRACT(rep, refuses(fixture, std::move(frame), s.segment, sent));
  co_await send_and_check(fixture, rep, s);
}

} // namespace segmentation_cases

inline constexpr const char* segmentation_case_names[] = {
    "tso_capabilities",    "segmented_ipv4", "segmented_ipv6",   "segmented_options",
    "segmented_one_piece", "segmented_cwr",  "segmented_refuses"};

template <class F>
report run_segmentation_case(F& f, std::string_view name) {
  static_assert(segmenting_packet_device<typename F::device_type>);
  using namespace segmentation_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry cases[] = {
      {"tso_capabilities", &capabilities<F>},
      {"segmented_ipv4", &segmented_ipv4<F>},
      {"segmented_ipv6", &segmented_ipv6<F>},
      {"segmented_options", &segmented_options<F>},
      {"segmented_one_piece", &segmented_one_piece<F>},
      {"segmented_cwr", &segmented_cwr<F>},
      {"segmented_refuses", &segmented_refuses<F>},
  };
  static_assert(std::size(cases) == std::size(segmentation_case_names));
  report r;
  for (const auto& c : cases) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(guarded(c.fn, f, r)))
      r.expr = "did not complete (stall or timeout)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no segmentation contract case of that name";
  return r;
}

} // namespace vtr::io::testing
