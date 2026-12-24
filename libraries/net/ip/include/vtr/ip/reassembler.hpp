// Makes whole packets of pieces (RFC 791 3.2, RFC 8200 4.5): every packet that comes in goes
// through add(), which gives back the whole ones, cut or not. It has no clock and needs no timer:
// a packet whose time is over goes at the next add(). What happens to pieces that overlap and to
// strangers that send many is in fragment_table.hpp. Nothing is reported to the sender: ICMP's
// "time exceeded" is optional for it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/io/address.hpp>
#include <vtr/ip/fragment_table.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ip {

// How long the pieces of a packet are waited for (RFC 1122 3.3.2: 60 to 120 seconds; RFC 8200 4.5).
inline constexpr time::duration reassembly_limit = time::seconds(60);

// What has become of cut packets.
struct reassembly_stats {
  std::uint64_t whole = 0;     // given to the program
  std::uint64_t spoiled = 0;   // pieces that overlapped, contradicted each other or were too large
  std::uint64_t timed_out = 0; // a piece was missing for too long
  std::uint64_t evicted = 0;   // gone for another one
  std::uint64_t no_memory = 0; // pieces for which the store had none
  std::uint64_t refused = 0;   // pieces with a header that cannot be accepted
};

// A store with one buffer for each place, inside itself.
template <std::size_t Packets, std::size_t Bytes>
class fixed_buffers {
public:
  using buffer = std::span<std::byte>;
  std::optional<buffer> acquire(std::size_t place) noexcept { return buffer(memory_[place]); }
  std::span<std::byte> bytes(buffer& of) noexcept { return of; }
  void release(buffer&) noexcept {}

private:
  std::array<std::array<std::byte, Bytes>, Packets> memory_;
};

namespace detail {

// What both families share: the places, the packet that was given out last, and the counts.
template <class Address, class Store, std::size_t Packets, std::size_t Headroom>
class reassembly {
public:
  using table = fragment_table<Address, Store>;
  // The header fields that the whole packet takes from its pieces.
  struct fields {
    std::uint8_t tos = 0, ttl = 0, next_header = 0; // the first piece's
    std::uint8_t marks = 0; // bit n: a piece had the ECN mark n (RFC 3168 5.3)
  };

  // The memory of the packet, headroom and data, if this was its last piece.
  std::optional<std::span<std::byte>> add(const fragment_key<Address>& who, std::uint32_t offset,
                                          std::span<const std::byte> data, bool more,
                                          const fields& piece, time::instant now,
                                          fields& out_first) noexcept {
    expire(now);
    const auto got = table_.add(who, offset, data, more, now);
    stats.evicted += got.evicted;
    if (got.at == nullptr) {
      stats.spoiled += got.result == piece_result::spoiled;
      stats.no_memory += got.result == piece_result::no_memory;
      return std::nullopt;
    }
    fields& all = fields_[static_cast<std::size_t>(got.at - places_.data())];
    if (got.begun)
      all.marks = 0;
    all.marks |= static_cast<std::uint8_t>(1u << (piece.tos & 3));
    if (offset == 0) {
      const std::uint8_t marks = all.marks;
      all = piece;
      all.marks = marks;
    }
    if (got.result != piece_result::whole)
      return std::nullopt;
    given_ = got.at;
    // A router that is full marks a piece 3, which must not get lost; with pieces whose sender
    // does not know the marks (0) the packet is to be dropped (RFC 3168 5.3).
    if ((all.marks & 0b1000) != 0) {
      if ((all.marks & 0b0001) != 0) {
        ++stats.spoiled;
        return std::nullopt;
      }
      all.tos |= 3;
    }
    ++stats.whole;
    out_first = all;
    return table_.bytes(*given_).first(Headroom + given_->pieces.payload_length());
  }
  void expire(time::instant now) noexcept {
    if (given_ != nullptr)
      table_.drop(*std::exchange(given_, nullptr));
    while (auto* const over = table_.next_expired(now)) {
      stats.timed_out += over->memory.has_value();
      table_.drop(*over);
    }
  }

  reassembly_stats stats;

private:
  std::array<typename table::place, Packets> places_{};
  std::array<fields, Packets> fields_{};
  table table_{places_, reassembly_limit, Headroom};
  typename table::place* given_ = nullptr; // a whole packet, which the program may still read
};

} // namespace detail

// Puts up to `Packets` cut IPv4 packets together at a time, in memory from a Store
// (fragment_table.hpp's fragment_store), whose buffers hold 20 bytes more than the data.
template <class Store, std::size_t Packets>
class reassembler_in {
public:
  // Call this for every packet. The whole packet: `packet` itself if it was never cut, else the
  // one that this piece completes, whose bytes are valid until the next call. Its checksum
  // needs no check, but its transport's does.
  std::optional<parsed> add(const parsed& packet, time::instant now) noexcept {
    all_.expire(now);
    if (!packet.h.is_fragment())
      return packet;
    if (check_options(packet.options) != options_verdict::ok) { // which the whole would not show
      ++all_.stats.refused;
      return std::nullopt;
    }
    typename shared::fields first{};
    const auto whole =
        all_.add({packet.h.source, packet.h.destination, packet.h.id, packet.h.protocol},
                 std::uint32_t{packet.h.fragment_offset} * 8, packet.payload,
                 packet.h.more_fragments, {.tos = packet.h.tos, .ttl = packet.h.ttl}, now, first);
    if (!whole)
      return std::nullopt;
    write(*whole, {.tos = first.tos,
                   .total_length = static_cast<std::uint16_t>(whole->size()),
                   .id = packet.h.id,
                   .ttl = first.ttl,
                   .protocol = packet.h.protocol,
                   .source = packet.h.source,
                   .destination = packet.h.destination});
    return parse(*whole, false);
  }
  [[nodiscard]] const reassembly_stats& stats() const noexcept { return all_.stats; }

private:
  using shared = detail::reassembly<io::ipv4_address, Store, Packets, header_size>;
  shared all_;
};
// The same with memory of its own: for each packet `Bytes` of data and about 180.
template <std::size_t Packets, std::size_t Bytes>
using reassembler = reassembler_in<fixed_buffers<Packets, header_size + Bytes>, Packets>;

namespace v6 {

// As ip::reassembler_in, for IPv6: 40 bytes more than the data. The extension headers before the
// fragment header are read and left out. Neighbor discovery is not accepted in pieces (RFC 6980 5).
template <class Store, std::size_t Packets>
class reassembler_in {
public:
  std::optional<parsed> add(const parsed& packet, time::instant now) noexcept {
    all_.expire(now);
    const auto outer = walk(packet, nullptr);
    if (!outer || outer->protocol != next::fragment)
      return packet; // what cannot be read is refused by whoever reads it next
    const fragment_info& piece = *outer->fragment;
    if (piece.offset == 0 && !complete_headers(packet, *outer)) {
      ++all_.stats.refused;
      return std::nullopt;
    }
    typename shared::fields first{};
    const auto whole = all_.add({packet.h.source, packet.h.destination, piece.id},
                                std::uint32_t{piece.offset} * 8, outer->upper, piece.more,
                                {.tos = packet.h.traffic_class,
                                 .ttl = packet.h.hop_limit,
                                 .next_header = piece.next_header},
                                now, first);
    if (!whole)
      return std::nullopt;
    write(*whole, {.traffic_class = first.tos,
                   .flow_label = packet.h.flow_label,
                   .payload_length = static_cast<std::uint16_t>(whole->size() - header_size),
                   .next_header = first.next_header,
                   .hop_limit = first.ttl,
                   .source = packet.h.source,
                   .destination = packet.h.destination});
    return parse(*whole, nullptr);
  }
  [[nodiscard]] const reassembly_stats& stats() const noexcept { return all_.stats; }

private:
  using shared = ip::detail::reassembly<io::ipv6_address, Store, Packets, header_size>;

  // The first piece has to hold all headers, the transport's too (RFC 7112 5), so that what is
  // refused for its headers cannot hide them in the second.
  static bool complete_headers(const parsed& packet, const chain& outer) noexcept {
    parsed inner = packet;
    inner.h.next_header = outer.fragment->next_header;
    inner.payload = outer.upper;
    if (inner.h.next_header == next::hop_by_hop)
      return false;
    chain_error stop;
    const auto inside = walk(inner, &stop);
    if (!inside) // a protocol that walk does not know is no fault
      return stop.code == param::unrecognized_next_header;
    if (inside->protocol == next::fragment)
      return false;
    if (inside->protocol == next::icmp6) {
      if (inside->upper.size() < 4)
        return false;
      const auto type = std::to_integer<std::uint8_t>(inside->upper[0]);
      return type < 133 || type > 137; // neighbor discovery's messages (RFC 4861 4)
    }
    return inside->upper.size() >= (inside->protocol == next::tcp   ? 20u
                                    : inside->protocol == next::udp ? 8u
                                                                    : 0u);
  }

  shared all_;
};
// The same with memory of its own: for each packet `Bytes` of data and about 220.
template <std::size_t Packets, std::size_t Bytes>
using reassembler = reassembler_in<fixed_buffers<Packets, header_size + Bytes>, Packets>;

} // namespace v6
} // namespace vtr::ip
