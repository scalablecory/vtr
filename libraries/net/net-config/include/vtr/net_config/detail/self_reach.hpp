// How a machine reaches itself, for net::machine: the native stack has no loopback interface, and
// a frame that a card sends does not come back to it.
//
// A connection to one of the machine's own addresses goes to a neighbor that does not exist: its
// address is the machine's link-local one with one bit changed. What the stack sends there is
// taken before the card sees it, and comes back as if the neighbor had sent it here, with the
// addresses of both ends exchanged (checksums hold: they are sums). So both ends of the
// connection are in this stack, as two different ones. Nothing of it is ever on the cable.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/stack.hpp>

namespace vtr::net::detail {

// Of either family, an IPv4 address mapped.
[[nodiscard]] inline bool is_unspecified(const io::ipv6_address& at) noexcept {
  return at.is_any() || (at.is_v4_mapped() && at.v4().is_any());
}
[[nodiscard]] inline bool is_loopback(const io::ipv6_address& at) noexcept {
  return at.is_loopback() || (at.is_v4_mapped() && at.v4().is_loopback());
}

class self_reach {
public:
  explicit self_reach(stack& machine) noexcept : machine_(&machine), card_(machine.mac()) {
    // Another address than the card's, and one that no manufacturer gives.
    card_.bytes[0] = static_cast<std::uint8_t>((card_.bytes[0] | 0x02) & 0xfe);
    card_.bytes[5] ^= 0x80;
  }

  // The neighbor's address; any() while the machine has no link-local one.
  [[nodiscard]] io::ipv6_address neighbor() const noexcept {
    io::ipv6_address at = machine_->ipv6_link_local();
    if (!at.is_any())
      at.bytes[15] ^= 1;
    return at;
  }

  // Whether the stack sends `frame` to the neighbor, or asks where it is.
  [[nodiscard]] bool takes(std::span<const std::byte> frame) const noexcept {
    if (frame.size() < ip_end)
      return false;
    if (std::memcmp(frame.data(), card_.bytes.data(), 6) == 0)
      return true;
    return asks_where(frame);
  }
  // Keeps it for deliver(). More than there is room for are lost, as on a cable.
  void put(lease frame) noexcept {
    if (count_ != frames_.size())
      frames_[(first_ + count_++) % frames_.size()] = std::move(frame);
  }
  [[nodiscard]] bool deliver() noexcept {
    const std::size_t now = count_; // what these cause waits for the next time
    for (std::size_t i = 0; i < now; ++i) {
      lease frame = std::move(frames_[first_]);
      first_ = (first_ + 1) % frames_.size();
      --count_;
      if (asks_where(frame.bytes()))
        answer(frame);
      else
        turn_round(frame.bytes());
      machine_->input(std::move(frame), true);
    }
    return now != 0;
  }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

private:
  // Ethernet's header, then IPv6's: source and destination are its last 32 bytes.
  static constexpr std::size_t ip_begin = 14, source = ip_begin + 8, destination = source + 16,
                               ip_end = ip_begin + 40, target = ip_end + 8;

  // A neighbor solicitation (RFC 4861 4.3) for the neighbor.
  [[nodiscard]] bool asks_where(std::span<const std::byte> frame) const noexcept {
    if (frame.size() < target + 16 || frame[12] != std::byte{0x86} || frame[13] != std::byte{0xdd})
      return false;
    if (frame[ip_begin + 6] != std::byte{ip::v6::next::icmp6} ||
        frame[ip_end] != std::byte{ip::icmp6::type::neighbor_solicitation})
      return false;
    const io::ipv6_address wanted = neighbor();
    return !wanted.is_any() && std::memcmp(&frame[target], wanted.bytes.data(), 16) == 0;
  }

  static void turn_round(std::span<std::byte> frame) noexcept {
    std::swap_ranges(&frame[0], &frame[6], &frame[6]);
    std::swap_ranges(&frame[source], &frame[destination], &frame[destination]);
  }
  // Makes the solicitation its own answer (RFC 4861 4.4), which is no longer than it.
  void answer(lease& frame) noexcept {
    const std::span<std::byte> all = frame.bytes();
    std::copy_n(&all[6], 6, &all[0]);
    std::memcpy(&all[6], card_.bytes.data(), 6);
    std::copy_n(&all[source], 16, &all[destination]);
    const io::ipv6_address me = neighbor();
    std::memcpy(&all[source], me.bytes.data(), 16);
    io::ipv6_address to;
    std::memcpy(to.bytes.data(), &all[destination], 16);
    const std::size_t size = ip::icmp6::nd::write_na(all.subspan(ip_end), me, true, true, card_);
    all[ip_begin + 4] = std::byte{0};
    all[ip_begin + 5] = static_cast<std::byte>(size);
    ip::icmp6::seal(me, to, all.subspan(ip_end, size));
    frame.trim_back(all.size() - ip_end - size);
  }

  stack* machine_;
  io::mac_address card_; // the neighbor's
  std::array<lease, 16> frames_;
  std::size_t first_ = 0, count_ = 0;
};

} // namespace vtr::net::detail
