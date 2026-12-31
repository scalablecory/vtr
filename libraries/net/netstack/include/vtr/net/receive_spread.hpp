// The rule by which a network card with several queues spreads what it receives, so that the
// stacks of several cores can go by the same one (receive side scaling): Toeplitz's hash of a
// frame's addresses and ports under a key of 40 bytes, whose lowest bits choose an entry of a
// table, which names the queue. The hash and its input are in Microsoft Learn, "RSS Hashing
// Functions" and "RSS Hashing Types".
//
//   net::receive_spread rule(key, cores);     // the key from draw_key(), new at each start
//   card.spread(rule.key(), entry of the table -> queue of rule.core_at(entry));
//   net::steer(rule, frame);                  // steering.hpp: the core whose the frame is
//
// With it a frame comes to the queue of the core that `steer` names. That saves work and
// nothing else: a card that spreads its frames by another rule makes them come to another
// core, which passes them on.
//
// It takes the place of flow_steering, whose SipHash no card computes. Who sees many of the
// addresses and ports and the queues they came to can find others that come to one queue: that
// costs balance, never correctness.
//
// What it names (steering.hpp says what a flow's local side is):
// - a TCP flow, whatever its ports: by the hash. A core that opens a connection has it only if
//   it takes a local port for which flow_owner() names it. For that its stack calls
//   next_connect_from(to, rule, core) right before the connect to `to`: the port is then such a
//   one of its share, or any free one of it when most of those are taken;
// - a UDP flow to a port below 49152: by the hash. A port from there on belongs to
//   port % cores, as with flow_steering: one core has that socket for all its peers;
// - a fragment: core 0, where datagrams are put together.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::net {

// Immutable once made, so that all cores read one.
class receive_spread {
public:
  static constexpr std::size_t key_bytes = 40;
  static constexpr std::size_t most_entries = 128;
  using key_type = std::array<std::byte, key_bytes>;

  // A key with which ports that follow each other, as those of one client's connections do, go to
  // all cores alike, from whichever port they begin, and also when they are two apart. Of keys
  // drawn blindly one in fifteen gives the fullest of eight cores more than 1.25 times the mean of
  // 128 such connections, and a few give it all. False when the source fails.
  // (The hash is linear, so each bit of a core's number is a parity of some bits of the port. If
  // the port's lowest bits alone choose the core, eight ports from a multiple of 8 on meet each of
  // eight cores once. In an even key the lowest seven are also independent of each other: 128
  // ports from a multiple of 128 on meet each of 128 entries once.)
  // Six bits for each of IPv4 and IPv6 are the same in all such keys, and a few more follow from
  // the others. Who guesses a key has those of its 320 less to guess, which helps nobody; and the
  // key guards the balance alone.
  template <random::entropy_source Source>
  [[nodiscard]] static bool draw_key(Source&& source, key_type& out) {
    if (!source.fill(out))
      return false;
    // The bytes that decide it, for IPv4 and for IPv6.
    for (const std::size_t at : {12u, 36u}) {
      set_lowest(out, at);
      for (int tries = 0; tries < 1000 && !even_part(out, at); ++tries) {
        if (!source.fill(std::span(out).subspan(at, 4)))
          return false;
        set_lowest(out, at);
      }
    }
    return true;
  }
  // Whether a key is as draw_key makes them.
  [[nodiscard]] static bool even(const key_type& key) noexcept {
    key_type same = key;
    set_lowest(same, 12);
    set_lowest(same, 36);
    return same == key && even_part(key, 12) && even_part(key, 36);
  }

  // `entries` is the length of the card's table: a power of two, at most most_entries. Its entries
  // go to the `cores` in turn. Panics for another length, or without a core.
  receive_spread(const key_type& key, std::uint16_t cores,
                 std::size_t entries = most_entries) noexcept
      : key_(key), cores_(cores), mask_(static_cast<std::uint32_t>(entries - 1)) {
    VTR_ASSERT(cores >= 1);
    VTR_ASSERT(entries >= 1 && entries <= most_entries && (entries & (entries - 1)) == 0);
    // The hash is the exclusive or of a part of the key for each bit of the input that is set: the
    // 32 bits that begin at the bit's own place. Here the sums of four bits each.
    for (std::size_t nibble = 0; nibble < sums_.size(); ++nibble)
      for (unsigned bit = 0; bit < 4; ++bit) {
        const std::uint32_t part = key_part(key, nibble * 4 + bit);
        for (unsigned value = 0; value < 16; ++value)
          if ((value & 8u >> bit) != 0)
            sums_[nibble][value] ^= part;
      }
  }

  [[nodiscard]] const key_type& key() const noexcept { return key_; }
  [[nodiscard]] std::uint16_t cores() const noexcept { return cores_; }
  [[nodiscard]] std::size_t entries() const noexcept { return std::size_t{mask_} + 1; }
  // Whose the frames are for which the hash chooses that entry.
  [[nodiscard]] std::uint16_t core_at(std::size_t entry) const noexcept {
    return static_cast<std::uint16_t>((entry & mask_) % cores_);
  }

  // Of a received frame's addresses, `alen` bytes each (4 or 16), and its ports.
  [[nodiscard]] std::uint32_t hash(const std::byte* source, const std::byte* destination,
                                   std::size_t alen, std::uint16_t source_port,
                                   std::uint16_t destination_port) const noexcept {
    std::uint32_t sum = 0;
    std::size_t at = 0; // nibbles of the input so far
    const auto add = [&](unsigned byte) {
      sum ^= sums_[at][byte >> 4] ^ sums_[at + 1][byte & 0xf];
      at += 2;
    };
    for (std::size_t i = 0; i < alen; ++i)
      add(std::to_integer<unsigned>(source[i]));
    for (std::size_t i = 0; i < alen; ++i)
      add(std::to_integer<unsigned>(destination[i]));
    for (const unsigned port : {source_port, destination_port}) {
      add(port >> 8);
      add(port & 0xff);
    }
    return sum;
  }

private:
  // The 32 bits of the key from bit `from` on, the highest first.
  [[nodiscard]] static std::uint32_t key_part(const key_type& key, std::size_t from) noexcept {
    std::uint64_t part = 0;
    for (std::size_t i = 0; i < 5; ++i)
      part = part << 8 | std::to_integer<std::uint64_t>(key[from / 8 + i]);
    return static_cast<std::uint32_t>(part >> (8 - from % 8));
  }
  // Whether the seven bits of the input that end before `end` choose an entry of 128 each by
  // themselves: whether what they add to it are seven independent vectors.
  [[nodiscard]] static bool independent(const key_type& key, std::size_t end) noexcept {
    std::array<std::uint32_t, 7> left; // reduced: at i, one whose highest bit is i, or 0
    left.fill(0);
    for (std::size_t bit = end - 7; bit < end; ++bit) {
      std::uint32_t rest = key_part(key, bit) & (most_entries - 1);
      for (std::size_t i = left.size(); i-- != 0 && rest != 0;) {
        if ((rest >> i) == 0)
          continue;
        if (left[i] == 0) {
          left[i] = rest;
          break;
        }
        rest ^= left[i];
      }
      if (rest == 0)
        return false;
    }
    return true;
  }
  // Bit `at` of a port and bit `to` of an entry, the lowest being 0, meet at one bit of the key,
  // and which one follows from their sum. So these six decide what the sending port's four lowest
  // bits do to the entry's three lowest. With them the port's lowest one, two and three bits each
  // choose among two, four and eight cores by themselves, and so do those from the second on.
  static constexpr std::array<bool, 6> lowest{true, true, false, true, false, false};
  // The place of the first of them in the key, whose sum is 0. Each further one is a bit before.
  static constexpr std::size_t lowest_at(std::size_t at) noexcept { return (at + 4) * 8 - 48 + 30; }
  static void set_lowest(key_type& key, std::size_t at) noexcept {
    for (std::size_t sum = 0; sum < lowest.size(); ++sum) {
      const std::size_t bit = lowest_at(at) - sum;
      const auto mask = std::byte{0x80} >> (bit % 8);
      key[bit / 8] = lowest[sum] ? key[bit / 8] | mask : key[bit / 8] & ~mask;
    }
  }
  // The key's four bytes from `at` on meet the ports of IPv4 (12) or IPv6 (36). Where these bytes
  // end, the input's sending port ended 48 bits before, and the receiving one 32 bits. Of the
  // former the lowest seven bits count, and of the latter those from the fourth on: a core chooses
  // among the ports of its share, and two, four and eight cores share by the three lowest.
  [[nodiscard]] static bool even_part(const key_type& key, std::size_t at) noexcept {
    const std::size_t end = (at + 4) * 8;
    return independent(key, end - 48) && independent(key, end - 32 - 3);
  }

  static constexpr std::size_t most_input = 2 * 16 + 2 * 2; // bytes
  key_type key_;
  std::uint16_t cores_;
  std::uint32_t mask_; // entries - 1
  std::array<std::array<std::uint32_t, 16>, most_input * 2> sums_{};
};

// --- what `steer` asks a rule (steering.hpp)

inline std::uint16_t steered_cores(const receive_spread& rule) noexcept { return rule.cores(); }

inline std::uint16_t flow_owner(const receive_spread& rule, const std::byte* local,
                                const std::byte* remote, std::size_t alen, std::uint16_t lport,
                                std::uint16_t rport, std::uint8_t proto) noexcept {
  if (proto == 17 && lport >= steering_ephemeral_min)
    return static_cast<std::uint16_t>(lport % rule.cores());
  return rule.core_at(rule.hash(remote, local, alen, rport, lport));
}

inline std::uint16_t fragment_owner(const receive_spread&, const std::byte*, const std::byte*,
                                    std::size_t) noexcept {
  return 0;
}

} // namespace vtr::net
