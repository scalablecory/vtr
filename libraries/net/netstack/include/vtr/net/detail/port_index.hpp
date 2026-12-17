// The ports the stack's UDP sockets and TCP listeners are bound to (decision 0113 item 15):
// a hash index from a port to the slots bound to it, so a datagram finds its socket, a SYN
// its listener, a bind its conflict and an ephemeral port search its free port in a few
// probes whatever the stack_limits' socket and listener counts. Open addressing with linear
// probing over buckets in the stack's table run (twice the entries at least, a power of
// two), removal by backward shift (no tombstones). Several UDP sockets may share a port
// (connected to different peers), so a lookup visits each entry of its port; the entries
// are the stack's own binds, so no peer chooses how they collide. For the stack only
// (stack.hpp); its tests use it. Bodies: src/port_index.cpp, but find's.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::net::detail {

// What an entry's slot number names: a UDP socket's slot or a TCP listener's.
enum class port_kind : std::uint8_t { udp, listener };

// A bucket: an entry, or empty (`slot` == empty).
struct port_entry {
  static constexpr std::uint32_t empty = 0xffffffff; // no UDP slot number is this
  std::uint32_t slot = empty;
  std::uint16_t port = 0;
  port_kind kind = port_kind::udp;
};

class port_index {
public:
  // The buckets an index of up to `entries` entries takes: a power of two at least twice
  // `entries` (0 for none; past std::size_t it saturates, a run no page source gives).
  static std::size_t buckets_for(std::size_t entries) noexcept;

  port_index() noexcept = default;
  // Over `buckets` (buckets_for's count, every one empty), which must outlive the index.
  explicit port_index(std::span<port_entry> buckets) noexcept;

  // `slot` of `kind` bound to `port`; at most buckets / 2 entries at once (the stack's
  // limits: one a socket and a listener).
  void insert(std::uint16_t port, port_kind kind, std::uint32_t slot) noexcept;
  // The entry insert made, which must be present.
  void erase(std::uint16_t port, port_kind kind, std::uint32_t slot) noexcept;
  // Whether anything is bound to `port`.
  [[nodiscard]] bool bound(std::uint16_t port) const noexcept {
    return find(port, [](port_kind, std::uint32_t) noexcept { return true; });
  }
  // Calls `fn(kind, slot)` for each entry bound to `port` until it returns true; whether
  // one did.
  template <class F>
  bool find(std::uint16_t port, F&& fn) const noexcept {
    if (buckets_ == nullptr)
      return false;
    for (std::size_t i = home(port); buckets_[i].slot != port_entry::empty; i = (i + 1) & mask_)
      if (buckets_[i].port == port && fn(buckets_[i].kind, buckets_[i].slot))
        return true;
    return false;
  }

private:
  // The bucket a port's probe starts at: its bits mixed, so ports equal in their low bits
  // (80 and 8080) start apart.
  [[nodiscard]] std::size_t home(std::uint16_t port) const noexcept {
    const std::uint32_t h = std::uint32_t{port} * 0x9e3779b1u;
    return (h ^ (h >> 16)) & mask_;
  }

  port_entry* buckets_ = nullptr; // null without any (a stack with no sockets or listeners)
  std::size_t mask_ = 0;          // their count less one
};

} // namespace vtr::net::detail
