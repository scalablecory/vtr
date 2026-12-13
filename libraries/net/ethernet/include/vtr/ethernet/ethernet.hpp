// Ethernet II framing and ARP (RFC 826) for IPv4 over Ethernet: codecs and a bounded
// neighbor cache. Sans-I/O: time is passed in, frames are byte spans.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ethernet {

inline constexpr std::size_t header_size = 14;
inline constexpr std::uint16_t type_ipv4 = 0x0800, type_arp = 0x0806, type_ipv6 = 0x86dd;

struct header {
  io::mac_address destination;
  io::mac_address source;
  std::uint16_t type = 0;
};

inline io::mac_address load_mac(const std::byte* p) noexcept {
  io::mac_address m;
  std::memcpy(m.bytes.data(), p, 6);
  return m;
}
inline void store_mac(std::byte* p, const io::mac_address& m) noexcept {
  std::memcpy(p, m.bytes.data(), 6);
}

// Rejects runt frames and 802.3 length fields (only Ethernet II is accepted).
inline std::optional<header> parse(std::span<const std::byte> f) noexcept {
  if (f.size() < header_size)
    return std::nullopt;
  header h{load_mac(f.data()), load_mac(f.data() + 6), load_be16(f.data() + 12)};
  if (h.type < 0x0600)
    return std::nullopt;
  return h;
}
inline void write(std::span<std::byte> out, const header& h) noexcept {
  store_mac(out.data(), h.destination);
  store_mac(out.data() + 6, h.source);
  store_be16(out.data() + 12, h.type);
}

// --- ARP ---------------------------------------------------------------------------------
inline constexpr std::size_t arp_size = 28;
enum class arp_op : std::uint16_t { request = 1, reply = 2 };

struct arp_packet {
  arp_op op = arp_op::request;
  io::mac_address sender_mac;
  io::ipv4_address sender_ip;
  io::mac_address target_mac;
  io::ipv4_address target_ip;
};

inline std::optional<arp_packet> parse_arp(std::span<const std::byte> p) noexcept {
  if (p.size() < arp_size)
    return std::nullopt;
  if (load_be16(p.data()) != 1 || load_be16(p.data() + 2) != type_ipv4 || p[4] != std::byte{6} ||
      p[5] != std::byte{4})
    return std::nullopt;
  const auto op = load_be16(p.data() + 6);
  if (op != 1 && op != 2)
    return std::nullopt;
  return arp_packet{static_cast<arp_op>(op),
                    load_mac(p.data() + 8),
                    {load_be32(p.data() + 14)},
                    load_mac(p.data() + 18),
                    {load_be32(p.data() + 24)}};
}
inline void write_arp(std::span<std::byte> out, const arp_packet& a) noexcept {
  store_be16(out.data(), 1);
  store_be16(out.data() + 2, type_ipv4);
  out[4] = std::byte{6};
  out[5] = std::byte{4};
  store_be16(out.data() + 6, static_cast<std::uint16_t>(a.op));
  store_mac(out.data() + 8, a.sender_mac);
  store_be32(out.data() + 14, a.sender_ip.value);
  store_mac(out.data() + 18, a.target_mac);
  store_be32(out.data() + 24, a.target_ip.value);
}

// Bounded neighbor cache. Entries are reachable (with an expiry) or incomplete (resolution
// in progress, with a retry schedule). When full, the least recently used entry is reused.
template <std::size_t N>
class neighbor_cache {
public:
  struct config {
    time::duration reachable = time::seconds(60);
    time::duration retry = time::seconds(1);
    unsigned max_retries = 3;
  };
  struct entry {
    io::ipv4_address ip{};
    io::mac_address mac{};
    time::instant expires{};    // reachable until
    time::instant next_retry{}; // incomplete: when to send the next request
    time::instant used{};
    unsigned retries = 0;
    bool valid = false;
    bool complete = false;
  };

  neighbor_cache() noexcept = default;
  explicit neighbor_cache(config c) noexcept : cfg_(c) {}

  // The MAC for `ip` if known and not expired.
  std::optional<io::mac_address> lookup(io::ipv4_address ip, time::instant now) noexcept {
    entry* e = find(ip);
    if (!e || !e->complete)
      return std::nullopt;
    e->used = now;
    if (now >= e->expires) {
      // Stale: keep using it but resolve again.
      e->complete = false;
      e->retries = 0;
      e->next_retry = now;
      earliest_ = std::min(earliest_, now);
      return e->mac;
    }
    return e->mac;
  }

  // Starts or continues resolution. Returns true if a request should be sent now.
  bool want_request(io::ipv4_address ip, time::instant now) noexcept {
    entry* e = find(ip);
    if (!e) {
      e = &victim();
      *e = entry{ip, {}, {}, now, now, 0, true, false};
      earliest_ = std::min(earliest_, now);
    }
    if (e->complete)
      return false;
    if (now < e->next_retry || e->retries > cfg_.max_retries)
      return false;
    ++e->retries;
    e->next_retry = now + cfg_.retry;
    earliest_ = std::min(earliest_, e->next_retry);
    return true;
  }

  // Records a mapping learned from an ARP packet. `create` adds a new entry (when the
  // packet was addressed to us); otherwise only existing entries are updated (RFC 826).
  bool learn(io::ipv4_address ip, io::mac_address mac, time::instant now, bool create) noexcept {
    if (ip.is_any() || ip.is_broadcast() || ip.is_multicast() || mac.is_multicast())
      return false;
    entry* e = find(ip);
    if (!e) {
      if (!create)
        return false;
      e = &victim();
    }
    *e = entry{ip, mac, now + cfg_.reachable, {}, now, 0, true, true};
    return true;
  }

  // Negative advice from a transport that is retransmitting to `ip` (RFC 1122 3.3.1.4,
  // RFC 9293 MUST-20): the entry turns stale, so the next lookup resolves it again while
  // frames still go to the MAC we know.
  void suspect(io::ipv4_address ip, time::instant now) noexcept {
    entry* e = find(ip);
    if (e && e->complete && e->expires > now)
      e->expires = now;
  }

  // Whether lookup(ip, now) gives a MAC now (a complete entry, stale or not).
  [[nodiscard]] bool resolved(io::ipv4_address ip) const noexcept {
    for (auto& e : entries_)
      if (e.valid && e.complete && e.ip == ip)
        return true;
    return false;
  }
  // Whether `ip` has an entry, complete or not (no side effects, unlike lookup()).
  [[nodiscard]] bool known(io::ipv4_address ip) const noexcept {
    for (auto& e : entries_)
      if (e.valid && e.ip == ip)
        return true;
    return false;
  }

  // Next time a pending resolution may want attention, for timers: a retry, or giving up
  // (service() reports the failure at the next_retry after the last request). O(1): a
  // lower bound, exact after service(); early only when a resolution finished since, and
  // then service() finds nothing due and makes it exact again.
  [[nodiscard]] time::instant next_deadline() const noexcept { return earliest_; }
  // Pending resolutions that should be retried at `now` (calls f(ip)); gives up after
  // max_retries, calling failed(ip).
  template <class F, class G>
  void service(time::instant now, F&& retry, G&& failed) noexcept {
    for (auto& e : entries_) {
      if (!e.valid || e.complete || now < e.next_retry)
        continue;
      if (e.retries > cfg_.max_retries) {
        e.valid = false;
        failed(e.ip);
      } else if (want_request(e.ip, now)) {
        retry(e.ip);
      }
    }
    earliest_ = time::instant::max();
    for (const auto& e : entries_)
      if (e.valid && !e.complete && e.next_retry < earliest_)
        earliest_ = e.next_retry;
  }
  void clear() noexcept {
    for (auto& e : entries_)
      e.valid = false;
    earliest_ = time::instant::max();
  }

private:
  entry* find(io::ipv4_address ip) noexcept {
    for (auto& e : entries_)
      if (e.valid && e.ip == ip)
        return &e;
    return nullptr;
  }
  entry& victim() noexcept {
    entry* v = &entries_[0];
    for (auto& e : entries_) {
      if (!e.valid)
        return e;
      if (e.used < v->used)
        v = &e;
    }
    return *v;
  }
  config cfg_{};
  entry entries_[N]{};
  time::instant earliest_ = time::instant::max(); // next_deadline(): a lower bound
};

} // namespace vtr::ethernet
