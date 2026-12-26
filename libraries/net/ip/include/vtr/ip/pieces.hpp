// Cuts an IPv4 packet that is larger than a link takes into pieces (RFC 791 3.2). The other end
// puts them together, as reassembler.hpp does here.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/ip/ipv4.hpp>

namespace vtr::ip {

// The pieces of a whole packet, for a link that takes `mtu` bytes at a time, headers included:
//
//   for (const std::span<std::byte> piece : ip::pieces_of(packet, 1500, id++))
//     send(piece);
//
// Each piece lies in `packet` itself, its header over the end of the piece before. So a piece must
// have left, or been copied, before the loop asks for the next: this is not for a send that is
// still under way after the call, as on a ring. Afterwards the packet is no longer whole.
//
// `id` is what the other end knows the pieces of one packet by. It must not come again to the same
// address while a piece of the first may still be on its way (RFC 6864 4.3), so count on from it,
// from a random start: somebody who guesses it can slip in a piece. Whoever gets one of your cut
// packets knows the next number, unless each destination has a count of its own.
//
// It is for packets of your own. "Don't fragment" is cleared in what is cut, which the sender may
// decide and a router may not. `packet` is as a writer of this library gives it: anything but one
// whole packet, to its last byte, without options, is a mistake of the program and panics. An
// empty one has no pieces, and one that fits is its own only piece, unchanged. No link takes less
// than 68 bytes (RFC 791 3.2): a smaller `mtu`, which a stranger's ICMP error may ask for, counts
// as 68.
class pieces_of {
public:
  static constexpr std::size_t least_mtu = 68;

  pieces_of(std::span<std::byte> packet, std::size_t mtu, std::uint16_t id) noexcept
      : packet_(packet), piece_(packet) {
    if (packet.empty())
      return;
    const auto whole = parse(packet, verify::no);
    if (!whole || whole->h.header_length != header_size || whole->h.is_fragment() ||
        whole->h.total_length != packet.size())
      vtr::panic("ip::pieces_of: not one whole packet without options");
    mtu = std::max(mtu, least_mtu);
    if (packet.size() <= mtu)
      return;
    header_ = whole->h;
    header_.id = id;
    header_.dont_fragment = false;
    each_ = (mtu - header_size) & ~std::size_t{7}; // offsets are counted in eights
    cut(0);
  }

  // For the loop alone: it moves the pieces_of on, which must stay where it is meanwhile.
  class iterator {
  public:
    using value_type = std::span<std::byte>;
    using difference_type = std::ptrdiff_t;
    value_type operator*() const noexcept { return of_->piece_; }
    iterator& operator++() noexcept {
      of_->next();
      return *this;
    }
    void operator++(int) noexcept { of_->next(); }
    bool operator==(std::default_sentinel_t) const noexcept { return of_->piece_.empty(); }

  private:
    friend pieces_of;
    explicit iterator(pieces_of& of) noexcept : of_(&of) {}
    pieces_of* of_;
  };
  // Once through: a second loop goes on where the first one stopped.
  [[nodiscard]] iterator begin() noexcept { return iterator(*this); }
  [[nodiscard]] static std::default_sentinel_t end() noexcept { return {}; }

private:
  void next() noexcept {
    if (header_.more_fragments)
      cut(at_ + each_);
    else
      piece_ = {};
  }
  // The piece whose data begins `at` bytes into the packet's data.
  void cut(std::size_t at) noexcept {
    const std::size_t left = packet_.size() - header_size - at, size = std::min(each_, left);
    at_ = at;
    piece_ = packet_.subspan(at, header_size + size);
    header_.total_length = static_cast<std::uint16_t>(piece_.size());
    header_.fragment_offset = static_cast<std::uint16_t>(at / 8);
    header_.more_fragments = size < left;
    write(piece_, header_);
  }

  std::span<std::byte> packet_, piece_;
  header header_;
  std::size_t each_ = 0, at_ = 0;
};

} // namespace vtr::ip
