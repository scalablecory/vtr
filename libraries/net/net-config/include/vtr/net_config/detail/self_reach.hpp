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
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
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
  // The stack has another hardware address, and so has the neighbor.
  void new_mac() noexcept { card_ = self_reach(*machine_).card_; }

  // The neighbor's address; any() while the machine has no link-local one.
  [[nodiscard]] io::ipv6_address neighbor() const noexcept {
    io::ipv6_address at = machine_->ipv6_link_local();
    if (!at.is_any())
      at.bytes[15] ^= 1;
    return at;
  }

  // Whether the stack sends `frame` to the neighbor, or asks where it is.
  // By the address and not by the card's: what the stack believes of a neighbor's card, anybody
  // on the cable can tell it.
  [[nodiscard]] bool takes(std::span<const std::byte> frame) const noexcept {
    return has_neighbor_at(frame, destination) || asks_where(frame);
  }
  // Whether a frame from the cable says that it comes from the machine itself.
  [[nodiscard]] bool forged(std::span<const std::byte> frame) const noexcept {
    return has_neighbor_at(frame, source);
  }
  // Keeps it for deliver(). More than there is room for are lost, as on a cable.
  void put(lease frame) noexcept {
    if (count_ != frames_.size())
      frames_[(first_ + count_++) % frames_.size()] = std::move(frame);
  }
  // `keeps(frame)`: whether it is for this stack; another core of the machine has it otherwise.
  template <class Keeps>
  [[nodiscard]] bool deliver(Keeps keeps) noexcept {
    const std::size_t now = count_; // what these cause waits for the next time
    for (std::size_t i = 0; i < now; ++i) {
      lease frame = std::move(frames_[first_]);
      first_ = (first_ + 1) % frames_.size();
      --count_;
      if (asks_where(frame.bytes())) {
        answer(frame);
      } else {
        turn_round(frame.bytes());
        if (!keeps(std::span<const std::byte>(frame.bytes())))
          continue;
      }
      machine_->input(std::move(frame), true);
    }
    return now != 0;
  }
  [[nodiscard]] bool deliver() noexcept {
    return deliver([](std::span<const std::byte>) noexcept { return true; });
  }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

private:
  // Ethernet's header, then IPv6's: source and destination are its last 32 bytes.
  static constexpr std::size_t ip_begin = 14, source = ip_begin + 8, destination = source + 16,
                               ip_end = ip_begin + 40, target = ip_end + 8;

  // An IPv6 frame with the neighbor's address at this place.
  [[nodiscard]] bool has_neighbor_at(std::span<const std::byte> frame,
                                     std::size_t place) const noexcept {
    if (frame.size() < std::max(ip_end, place + 16) || frame[12] != std::byte{0x86} ||
        frame[13] != std::byte{0xdd})
      return false;
    const io::ipv6_address wanted = neighbor();
    return !wanted.is_any() && std::memcmp(&frame[place], wanted.bytes.data(), 16) == 0;
  }
  // A neighbor solicitation (RFC 4861 4.3) for the neighbor.
  [[nodiscard]] bool asks_where(std::span<const std::byte> frame) const noexcept {
    return has_neighbor_at(frame, target) &&
           frame[ip_begin + 6] == std::byte{ip::v6::next::icmp6} &&
           frame[ip_end] == std::byte{ip::icmp6::type::neighbor_solicitation};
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

// The machine's card for receive_loop, without the frames that say they come from the neighbor
// that does not exist: those come empty, which the stack drops. So nobody on the cable gets
// between the machine and itself, or is taken for it.
template <io::packet_device Card>
class guarded_card {
public:
  guarded_card(Card& card, const self_reach& self) noexcept : card_(&card), self_(&self) {}

  class next_frame {
  public:
    next_frame(guarded_card& on, lease into, io::cancel_token stop)
        : self_(on.self_), wait_(on.card_->receive(std::move(into), stop)) {}
    bool await_ready() noexcept { return wait_.await_ready(); }
    auto await_suspend(std::coroutine_handle<> caller) noexcept {
      return wait_.await_suspend(caller);
    }
    io::completion<std::size_t> await_resume() {
      io::completion<std::size_t> got = wait_.await_resume();
      if (got.status && self_->forged(got.buffer.bytes())) {
        got.buffer.clear();
        got.status = 0;
      }
      return got;
    }

  private:
    const self_reach* self_;
    decltype(std::declval<Card&>().receive(lease{}, io::cancel_token{})) wait_;
  };
  next_frame receive(lease into, io::cancel_token stop = {}) {
    return {*this, std::move(into), stop};
  }
  io::outcome<void> try_transmit(lease frame) { return card_->try_transmit(std::move(frame)); }
  [[nodiscard]] io::mac_address mac() const noexcept { return card_->mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return card_->capabilities();
  }
  [[nodiscard]] bool rx_checksum_ok() const noexcept
    requires requires(const Card& card) { card.rx_checksum_ok(); }
  {
    return card_->rx_checksum_ok();
  }

private:
  Card* card_;
  const self_reach* self_;
};

} // namespace vtr::net::detail
