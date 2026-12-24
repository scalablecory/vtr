// Which machine on the wire an IPv4 packet goes to (RFC 826, RFC 1122 3.3.1): the router or the
// receiver itself, its hardware address, the questions to find it, and the answers to those who
// ask for us. It has no clock and sends nothing: the time is passed in, and next_output() gives
// the frames. For IPv4 only: IPv6 finds its neighbors in another way (RFC 4861).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ethernet/frame.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ethernet {

// What to do with a packet.
enum class answer : std::uint8_t {
  send,      // to the hardware address that comes with it
  wait,      // it is being asked for: call next_output, and try again after the next learn()
  no_router, // it is not on this wire and there is no router, or it is our own address
  too_many,  // half of the places are being asked for already: drop it
};
// Where a packet goes.
struct way {
  ethernet::answer answer = ethernet::answer::no_router;
  io::mac_address mac; // for `send`
};

// What an ARP packet was, besides something to learn from.
enum class heard : std::uint8_t {
  nothing,  // no more than that
  question, // for our address: send write_arp_reply
  conflict, // another machine says that it has our address
};

// The next thing to be done about a neighbor.
struct resolver_output {
  io::ipv4_address who;
  std::span<std::byte> question; // a frame to send, in the caller's room
  // `who` was asked for the last time and has not answered: packets that wait for it can go.
  [[nodiscard]] bool unanswered() const noexcept { return question.empty(); }
};

// Knows N neighbors. A new one takes the place of the one unused longest; those that are still
// being asked for keep theirs, and are at most half of the N.
template <std::size_t N>
class resolver {
public:
  using timing = typename neighbor_cache<N>::config; // by default 4 questions, a second apart

  resolver(const io::mac_address& mine, const ip::interface_config& net, timing times = {}) noexcept
      : cache_(times), net_(net), mine_(mine) {}

  // Our address, mask or router has changed: all neighbors are forgotten.
  void readdress(const ip::interface_config& net) noexcept {
    net_ = net;
    cache_.clear();
  }

  // Where a packet for `to` goes, which may be a broadcast or a group.
  way find(io::ipv4_address to, time::instant now) noexcept {
    if (to.is_broadcast() || to == net_.subnet_broadcast())
      return {answer::send, io::mac_address::broadcast()};
    if (to.is_multicast())
      return {answer::send, io::mac_address::for_ipv4_multicast(to)};
    return find_hop(net_.next_hop(to), now);
  }
  // The same for a neighbor that the program has chosen, as from routes of its own.
  way find_hop(io::ipv4_address neighbor, time::instant now) noexcept {
    if (neighbor.is_any() || neighbor == net_.address)
      return {};
    if (const auto mac = cache_.lookup(neighbor, now))
      return {answer::send, *mac};
    return {cache_.begin(neighbor, now) ? answer::wait : answer::too_many, {}};
  }

  // Each ARP packet that comes in. Learns a new neighbor only from a packet that is meant for us,
  // and believes what it says: ARP has no proof.
  heard learn(const arp_packet& arp, time::instant now) noexcept {
    if (!net_.configured() || arp.sender_mac.is_multicast() || arp.sender_mac == mine_)
      return heard::nothing; // the second: our own frame, sent back by a switch or a radio
    if (arp.sender_ip == net_.address)
      return heard::conflict;
    const bool for_us = arp.target_ip == net_.address;
    // 0.0.0.0 asks whether an address is free (RFC 5227 2.1.1): ours is not.
    if (!arp.sender_ip.is_any()) {
      const bool neighbor = net_.on_link(arp.sender_ip) || arp.sender_ip == net_.gateway;
      if (!neighbor || !net_.can_answer(arp.sender_ip))
        return heard::nothing;
      cache_.learn(arp.sender_ip, arp.sender_mac, now, for_us);
    }
    return for_us && arp.op == arp_op::request ? heard::question : heard::nothing;
  }
  // The transport hears nothing from `neighbor` (RFC 1122 3.3.1.4): it is asked for again, and
  // still used meanwhile.
  void suspect(io::ipv4_address neighbor, time::instant now) noexcept {
    cache_.suspect(neighbor, now);
  }

  // What is due, one at a time: call it until there is nothing, after each find() and when
  // next_deadline() has come. A question is written into `room`, which has 60 bytes at least.
  std::optional<resolver_output> next_output(std::span<std::byte> room,
                                             time::instant now) noexcept {
    VTR_ASSERT(room.size() >= min_frame);
    const auto due = cache_.next_due(now);
    if (!due)
      return std::nullopt;
    if (due->failed)
      return resolver_output{due->ip, {}};
    const auto question = write_arp_frame(room, io::mac_address::broadcast(),
                                          {arp_op::request, mine_, net_.address, {}, due->ip});
    return resolver_output{due->ip, *question}; // there is room
  }
  [[nodiscard]] time::instant next_deadline() const noexcept { return cache_.next_deadline(); }

private:
  neighbor_cache<N> cache_;
  ip::interface_config net_;
  io::mac_address mine_;
};

} // namespace vtr::ethernet
