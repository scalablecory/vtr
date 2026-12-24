// Puts packets together again that a sender or a router has cut into pieces.
#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <vector>
#include <vtr/ip/packet.hpp>
#include <vtr/ip/reassembler.hpp>

namespace ip = vtr::ip;
using vtr::io::ipv4_address;
using vtr::io::ipv6_address;
using vtr::time::instant;

// The bench: `size` bytes of `whole`, from `from` on, in a packet of their own.
std::vector<std::byte> piece(std::uint16_t id, std::span<const std::byte> whole, std::size_t from,
                             std::size_t size) {
  std::vector<std::byte> packet(ip::header_size);
  const auto part = whole.subspan(from, size);
  packet.insert(packet.end(), part.begin(), part.end());
  ip::write(packet, {.total_length = static_cast<std::uint16_t>(packet.size()),
                     .id = id,
                     .more_fragments = from + size < whole.size(),
                     .fragment_offset = static_cast<std::uint16_t>(from / 8),
                     .protocol = ip::proto::udp,
                     .source = ipv4_address::from_octets(192, 168, 1, 7),
                     .destination = ipv4_address::from_octets(192, 168, 1, 20)});
  return packet;
}
std::vector<std::byte> numbers(std::size_t size) {
  std::vector<std::byte> out(size);
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<std::byte>(i % 251);
  return out;
}

void collect() {
  const auto whole = numbers(3000), other = std::vector<std::byte>(3000);
  instant now{};
  // guide: reassembler
  ip::reassembler<4, 4096> pieces; // up to four packets at a time, of 4096 bytes of data each

  const auto hear = [&](const char* what, std::span<const std::byte> packet) {
    const auto outer = ip::parse(packet, ip::verify::yes);
    if (!outer)
      return;
    if (const auto got = pieces.add(*outer, now)) // a whole packet comes back as it is
      std::printf("%s: %zu bytes from %u.%u.%u.%u\n", what, got->payload.size(),
                  got->h.source.octet(0), got->h.source.octet(1), got->h.source.octet(2),
                  got->h.source.octet(3));
    else
      std::printf("%s: not whole\n", what);
  };
  // guide: end

  hear("the last piece", piece(1, whole, 2960, 40));
  hear("the first", piece(1, whole, 0, 1480));
  hear("the first again", piece(1, whole, 0, 1480));
  hear("the middle", piece(1, whole, 1480, 1480));

  hear("another packet", piece(2, whole, 0, 1480));
  hear("a piece that writes over it", piece(2, other, 8, 1480));
  hear("the right one again", piece(2, whole, 0, 1480));
  hear("and the rest", piece(2, whole, 1480, 1520));

  hear("a third packet", piece(3, whole, 0, 2960));
  now += vtr::time::seconds(61);
  hear("its end, too late", piece(3, whole, 2960, 40));

  hear("one that was never cut", piece(4, whole, 0, 3000));
  const auto& s = pieces.stats();
  std::printf("%llu whole, %llu spoiled, %llu given up\n", static_cast<unsigned long long>(s.whole),
              static_cast<unsigned long long>(s.spoiled),
              static_cast<unsigned long long>(s.timed_out));
}

// guide: store
// Takes 64 KiB from the heap for a packet that has begun, and gives them back when it is over.
struct from_heap {
  using buffer = std::unique_ptr<std::byte[]>;
  static constexpr std::size_t size = 65536;

  // For the packet in this place, 0 to 7; nothing if there is no memory now.
  std::optional<buffer> acquire(std::size_t /*place*/) noexcept {
    buffer b(new (std::nothrow) std::byte[size]);
    return b ? std::optional(std::move(b)) : std::nullopt;
  }
  std::span<std::byte> bytes(buffer& b) noexcept { return {b.get(), size}; }
  void release(buffer& b) noexcept { b.reset(); }
};
using large_pieces = ip::v6::reassembler_in<from_heap, 8>;
// guide: end

void collect_large() {
  constexpr auto from = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7);
  constexpr auto to = ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20);
  // The bench: 60,000 bytes for UDP, whose header is in the first piece.
  const auto whole = numbers(60'000);
  large_pieces pieces;
  for (std::size_t at = 0; at < whole.size(); at += 1232) {
    const std::size_t size = std::min<std::size_t>(1232, whole.size() - at);
    std::vector<std::byte> data(ip::v6::fragment_header_size + size);
    ip::v6::write_fragment_header(data, ip::proto::udp, static_cast<std::uint16_t>(at / 8),
                                  at + size < whole.size(), 7);
    std::ranges::copy(std::span(whole).subspan(at, size),
                      data.begin() + ip::v6::fragment_header_size);
    std::array<std::byte, 1280> room;
    const auto packet = ip::write_packet(room, ip::v6::next::fragment, data, from, to);
    const auto outer = packet ? ip::v6::parse(*packet) : std::unexpected(packet.error());
    if (!outer)
      return;
    if (const auto got = pieces.add(*outer, instant{}))
      std::printf("over IPv6: %zu bytes, %s\n", got->payload.size(),
                  std::ranges::equal(got->payload, whole) ? "as sent" : "damaged");
  }
}

int main() {
  collect();
  collect_large();
}
