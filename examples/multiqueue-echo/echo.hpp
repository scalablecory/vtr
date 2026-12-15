// multiqueue-echo's per-core echo loop, generic over the queue and the pool so that a
// hosted test (tests/echo_test.cpp) runs it: the image (uefi.cpp) runs it on each core's
// virtio-net queue pair.
#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace mq_echo {

inline constexpr std::uint8_t our_ip[4] = {192, 168, 100, 2};
inline constexpr std::uint16_t echo_port = 7, stop_port = 9;

// One core's counts.
struct counts {
  std::uint64_t echoed = 0, arp_replies = 0, other = 0, tx_full = 0, pool_empty = 0;
};

inline std::uint16_t be16(const std::byte* p) noexcept {
  return static_cast<std::uint16_t>((std::to_integer<unsigned>(p[0]) << 8) |
                                    std::to_integer<unsigned>(p[1]));
}
inline void swap_bytes(std::byte* a, std::byte* b, std::size_t n) noexcept {
  for (std::size_t i = 0; i < n; ++i) {
    const std::byte t = a[i];
    a[i] = b[i];
    b[i] = t;
  }
}

enum class verdict { drop, reply, stop };

// Turns the frame around in place where it is an ARP request for our address or a UDP
// datagram to the echo port. Swapping the addresses and ports leaves the IPv4 and UDP
// checksums valid (both are sums, and the pseudo-header holds both addresses), so nothing
// is recomputed; checksum offload is off, so the device hands over complete checksums.
inline verdict turn_around(std::span<std::byte> f, const vtr::io::mac_address& mac,
                           counts& c) noexcept {
  if (f.size() < 14)
    return verdict::drop;
  std::byte* p = f.data();
  const std::uint16_t type = be16(p + 12);
  if (type == 0x0806 && f.size() >= 42) { // ARP over Ethernet and IPv4
    std::byte* a = p + 14;
    if (be16(a) != 1 || be16(a + 2) != 0x0800 || a[4] != std::byte{6} || a[5] != std::byte{4} ||
        be16(a + 6) != 1 || std::memcmp(a + 24, our_ip, 4) != 0)
      return verdict::drop;
    a[7] = std::byte{2};            // reply
    std::memcpy(a + 18, a + 8, 10); // target = the requester (MAC and address)
    std::memcpy(a + 8, mac.bytes.data(), 6);
    std::memcpy(a + 14, our_ip, 4);
    std::memcpy(p, a + 18, 6); // Ethernet: to the requester, from us
    std::memcpy(p + 6, mac.bytes.data(), 6);
    ++c.arp_replies;
    return verdict::reply;
  }
  if (type != 0x0800 || f.size() < 14 + 20 + 8)
    return verdict::drop;
  std::byte* ip = p + 14;
  const unsigned ihl = (std::to_integer<unsigned>(ip[0]) & 0xf) * 4;
  if ((std::to_integer<unsigned>(ip[0]) >> 4) != 4 || ihl < 20 || f.size() < 14 + ihl + 8 ||
      ip[9] != std::byte{17} || std::memcmp(ip + 16, our_ip, 4) != 0 ||
      (be16(ip + 6) & 0x3fff) != 0) // not a fragment
    return verdict::drop;
  std::byte* udp = ip + ihl;
  const std::uint16_t dport = be16(udp + 2);
  if (dport == stop_port)
    return verdict::stop;
  if (dport != echo_port)
    return verdict::drop;
  swap_bytes(p, p + 6, 6);
  swap_bytes(ip + 12, ip + 16, 4);
  swap_bytes(udp, udp + 2, 2);
  ++c.echoed;
  return verdict::reply;
}

// Echoes what `q` receives until `stop`; a stop datagram calls `on_stop()`. `Queue` has
// mac(), receive(lease, token) (an awaitable completion of the frame's length) and
// try_transmit(lease); `Pool` has try_acquire().
template <class Queue, class Pool, class OnStop>
vtr::task<void> echo(vtr::exec::executor& ex, Queue& q, Pool& pool, counts& c, OnStop on_stop,
                     vtr::io::cancel_token stop) {
  const auto mac = q.mac();
  while (!stop.requested()) {
    vtr::lease l = pool.try_acquire();
    if (l.empty()) { // every buffer is posted or in flight: transmits give them back
      ++c.pool_empty;
      // Arming cannot fail (decision 0093): this always waits the millisecond.
      (void)co_await ex.sleep_for(vtr::time::milliseconds(1), stop);
      continue;
    }
    // A device that stopped or failed throws (io::packet_device): the echo ends, as on a code.
    vtr::io::completion<std::size_t> r{std::unexpected(vtr::io::error::canceled), {}};
    try {
      r = co_await q.receive(std::move(l), stop);
    } catch (const vtr::failure&) {
    }
    if (!r.status)
      co_return;
    switch (turn_around(r.buffer.bytes().first(*r.status), mac, c)) {
    case verdict::reply: {
      bool sent = false;
      try {
        sent = q.try_transmit(std::move(r.buffer)).has_value();
      } catch (const vtr::failure&) { // refused or failed: dropped as a full ring's is
      }
      if (!sent)
        ++c.tx_full; // the frame is dropped (the sender retries); its lease returns
      break;
    }
    case verdict::stop:
      on_stop();
      break;
    case verdict::drop:
      ++c.other;
      break;
    }
  }
}

} // namespace mq_echo
