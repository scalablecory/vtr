// Puts packets together again that a sender or a router has cut into pieces.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/reassembly.hpp>
#include <vtr/time/time.hpp>

namespace ip = vtr::ip;
using vtr::io::ipv4_address;
using vtr::time::instant;

// guide: collector
// Collects the pieces of up to four packets at a time, of 4096 bytes of data at most.
class collector {
public:
  // Takes a piece. Returns the packet's data when that was the last one missing, valid
  // until the next call; empty otherwise.
  std::span<const std::byte> add(const ip::parsed& piece, instant now) {
    slot& s = slot_for(piece.h, now);
    if (s.spoiled)
      return {};
    const auto result =
        s.pieces.add(s.data, piece.h.fragment_offset * 8u, piece.payload, piece.h.more_fragments);
    using enum ip::fragment_tracker::result;
    if (result == complete) {
      s.free = true;
      return std::span(s.data).first(s.pieces.payload_length());
    }
    s.spoiled = result != incomplete; // too big, or two pieces that contradict each other
    return {};
  }

private:
  struct slot {
    bool free = true;
    bool spoiled = false; // takes the packet's other pieces, and forgets them
    ip::header head;      // of its first piece to come
    instant until;
    ip::fragment_tracker pieces;
    std::array<std::byte, 4096> data;
  };

  slot& slot_for(const ip::header& h, instant now) {
    for (slot& s : slots_)
      if (!s.free && now < s.until && s.head.id == h.id && s.head.source == h.source &&
          s.head.destination == h.destination && s.head.protocol == h.protocol)
        return s;
    // A free slot, or one whose time is over, or the oldest.
    slot& s = *std::ranges::min_element(
        slots_, {}, [](const slot& x) { return x.free ? instant::min() : x.until; });
    s.free = s.spoiled = false;
    s.head = h;
    s.until = now + vtr::time::seconds(30);
    s.pieces.reset();
    return s;
  }
  std::array<slot, 4> slots_;
};
// guide: end

// The bench: one piece of a packet, as it comes in.
struct piece {
  std::vector<std::byte> packet;

  piece(std::uint16_t id, std::span<const std::byte> whole, std::size_t from, std::size_t size)
      : packet(ip::header_size) {
    const auto part = whole.subspan(from, size);
    packet.insert(packet.end(), part.begin(), part.end());
    ip::write(packet, {.total_length = static_cast<std::uint16_t>(packet.size()),
                       .id = id,
                       .more_fragments = from + size < whole.size(),
                       .fragment_offset = static_cast<std::uint16_t>(from / 8),
                       .protocol = ip::proto::udp,
                       .source = ipv4_address::from_octets(192, 168, 1, 7),
                       .destination = ipv4_address::from_octets(192, 168, 1, 20)});
  }
};

int main() {
  std::vector<std::byte> whole(3000);
  for (std::size_t i = 0; i < whole.size(); ++i)
    whole[i] = static_cast<std::byte>(i % 251);

  collector pieces;
  instant now{};
  const auto hear = [&](const char* what, const piece& p) {
    const auto got = ip::parse(p.packet, true);
    if (!got || !got->h.is_fragment()) // a whole packet needs none of this
      return;
    const auto data = pieces.add(*got, now);
    std::printf("%s: %s\n", what,
                data.empty()                      ? "not whole"
                : std::ranges::equal(data, whole) ? "3000 bytes, as sent"
                                                  : "wrong bytes");
  };

  hear("the last piece", piece(1, whole, 2960, 40));
  hear("the first", piece(1, whole, 0, 1480));
  hear("the first again", piece(1, whole, 0, 1480));
  hear("the middle", piece(1, whole, 1480, 1480));

  std::vector<std::byte> other(3000); // zeros
  hear("another packet", piece(2, whole, 0, 1480));
  hear("a piece that writes over it", piece(2, other, 8, 1480));
  hear("the right one again", piece(2, whole, 0, 1480));
  hear("and the rest", piece(2, whole, 1480, 1520));

  hear("a third packet", piece(3, whole, 0, 2960));
  now += vtr::time::seconds(31);
  hear("its end, too late", piece(3, whole, 2960, 40));
}
