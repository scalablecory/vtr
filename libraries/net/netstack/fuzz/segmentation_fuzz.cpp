// The software segmenter and checksum completer (vtr/net/segmentation.hpp), which take frames
// a stack built for a device. Byte 0 chooses the case: below 0x80, the rest is a frame taken
// as is (anything at all: neither function may read or write outside it); otherwise the
// input describes a TCP segment, built here: bit 0 IPv6, bits 1-3 the IPv4 option words,
// bits 4-6 the TCP option words; byte 1 the TCP flags, bytes 2-3 the segment size, the
// rest the payload. For a built segment the pieces must carry the payload in order, each
// within the segment size, with contiguous sequence numbers, FIN and PSH only on the last,
// CWR only on the first, valid IPv4 header and TCP checksums and the right IP lengths.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/net/segmentation.hpp>

using namespace vtr;

namespace {

void require(bool ok) {
  if (!ok)
    std::abort();
}

std::uint16_t tcp_sum(std::span<const std::byte> piece, bool v6, std::size_t ip, std::size_t tcp) {
  const std::size_t alen = v6 ? 16 : 4;
  const std::size_t src = v6 ? ip + 8 : ip + 12;
  const std::size_t len = piece.size() - tcp;
  std::uint32_t s = vtr::ip::checksum_add(0, piece.subspan(src, 2 * alen));
  s += 6u + static_cast<std::uint32_t>(len >> 16) + static_cast<std::uint32_t>(len & 0xffff);
  return vtr::ip::checksum_fold(vtr::ip::checksum_add(s, piece.subspan(tcp)));
}

void raw(std::span<const std::uint8_t> in) {
  std::vector<std::byte> f(in.size());
  if (!in.empty())
    std::memcpy(f.data(), in.data(), in.size());
  const std::uint32_t seg = in.size() >= 2 ? in[0] * 8u + in[1] : 0;
  std::vector<std::byte> scratch(seg + 128);
  net::segment_tcp_frame(f, seg, scratch, [](std::span<const std::byte>) {});
  (void)net::partial_checksum_ok(f);
  (void)net::complete_checksum(f);
}

void built(std::span<const std::uint8_t> in) {
  if (in.size() < 4)
    return;
  const bool v6 = (in[0] & 1) != 0;
  const std::size_t ip_opts = v6 ? 0 : ((in[0] >> 1) & 7u) * 4;
  const std::size_t tcp_opts = ((in[0] >> 4) & 7u) * 4;
  const auto flags = static_cast<std::uint8_t>(in[1]);
  const std::uint32_t seg = load_be16(reinterpret_cast<const std::byte*>(in.data() + 2));
  const auto payload = in.subspan(4);

  const std::size_t ip = 14, iph = v6 ? 40 : 20 + ip_opts, tcp = ip + iph;
  const std::size_t th = 20 + tcp_opts, hdrs = tcp + th;
  std::vector<std::byte> f(hdrs + payload.size());
  if (v6 && f.size() - ip - 40 > 0xffff)
    return;
  if (!v6 && f.size() - ip > 0xffff)
    return;
  store_be16(f.data() + 12, v6 ? 0x86dd : 0x0800);
  if (v6) {
    f[ip] = std::byte{0x60};
    store_be16(f.data() + ip + 4, static_cast<std::uint16_t>(f.size() - ip - 40));
    f[ip + 6] = std::byte{6};
    f[ip + 7] = std::byte{64};
    for (std::size_t i = 0; i < 32; ++i)
      f[ip + 8 + i] = std::byte(static_cast<unsigned char>(i * 13 + 1));
  } else {
    f[ip] = std::byte(static_cast<unsigned char>(0x40 | iph / 4));
    store_be16(f.data() + ip + 2, static_cast<std::uint16_t>(f.size() - ip));
    store_be16(f.data() + ip + 4, 0xfff0); // the identification wraps within a frame
    f[ip + 8] = std::byte{64};
    f[ip + 9] = std::byte{6};
    store_be32(f.data() + ip + 12, 0x0a000001);
    store_be32(f.data() + ip + 16, 0x0a000002);
    for (std::size_t i = 20; i < iph; ++i)
      f[ip + i] = std::byte{1}; // NOP options
  }
  store_be16(f.data() + tcp, 4000);
  store_be16(f.data() + tcp + 2, 80);
  constexpr std::uint32_t seq0 = 0xffffff00; // the sequence wraps too
  store_be32(f.data() + tcp + 4, seq0);
  f[tcp + 12] = std::byte(static_cast<unsigned char>(th / 4 << 4));
  f[tcp + 13] = std::byte{flags};
  for (std::size_t i = 20; i < th; ++i)
    f[tcp + i] = std::byte{1};
  if (!payload.empty())
    std::memcpy(f.data() + hdrs, payload.data(), payload.size());

  // The partial checksum a stack writes for the device: complete_checksum makes it whole.
  std::vector<std::byte> whole = f;
  require(net::complete_checksum(whole));
  require(tcp_sum(whole, v6, ip, tcp) == 0);

  std::vector<std::byte> scratch(hdrs + seg);
  std::vector<std::byte> joined;
  std::size_t pieces = 0;
  std::uint32_t next_seq = seq0;
  const bool done = net::segment_tcp_frame(f, seg, scratch, [&](std::span<const std::byte> p) {
    require(p.size() >= hdrs && p.size() - hdrs <= seg);
    require(p.size() - hdrs > 0 || payload.empty());
    // The addresses and ports are the frame's.
    const std::size_t addrs = v6 ? ip + 8 : ip + 12;
    require(std::memcmp(p.data() + addrs, f.data() + addrs, tcp + 4 - addrs) == 0);
    require(load_be32(p.data() + tcp + 4) == next_seq);
    next_seq += static_cast<std::uint32_t>(p.size() - hdrs);
    const auto fl = std::to_integer<std::uint8_t>(p[tcp + 13]);
    const bool last = joined.size() + (p.size() - hdrs) == payload.size();
    require((fl & 0x09) == (last ? (flags & 0x09) : 0));
    require((fl & 0x80) == (pieces == 0 ? (flags & 0x80) : 0));
    require((fl & 0x76) == (flags & 0x76));
    if (v6) {
      require(load_be16(p.data() + ip + 4) == p.size() - ip - 40);
    } else {
      require(load_be16(p.data() + ip + 2) == p.size() - ip);
      require(load_be16(p.data() + ip + 4) == static_cast<std::uint16_t>(0xfff0 + pieces));
      require(vtr::ip::checksum(p.subspan(ip, iph)) == 0);
    }
    require(tcp_sum(p, v6, ip, tcp) == 0);
    joined.insert(joined.end(), p.begin() + static_cast<std::ptrdiff_t>(hdrs), p.end());
    ++pieces;
  });
  require(done == (seg != 0));
  if (done) {
    require(joined.size() == payload.size());
    require(payload.empty() || std::memcmp(joined.data(), payload.data(), payload.size()) == 0);
    require(pieces == (payload.empty() ? 1 : (payload.size() + seg - 1) / seg));
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::span<const std::uint8_t> in(data + 1, size - 1);
  if (data[0] < 0x80)
    raw(in);
  else
    built(std::span<const std::uint8_t>(data, size));
  return 0;
}
