// A Linux TAP device driven by the ring: a packet_device for running the native network
// stack as an ordinary process (the "Linux, native stack" composition). Opening a TAP needs
// CAP_NET_ADMIN, which a user+network namespace provides.
#pragma once

#include <vtr/uring/net.hpp>

namespace vtr::uring {

class tap_device {
public:
  tap_device() noexcept = default;
  // Attaches to (or creates) the TAP interface `name`. `mac` is the address the stack uses
  // on the link; it is distinct from the kernel-side interface's own address.
  static io::result<tap_device> open(ring& r, const char* name, io::mac_address mac,
                                     std::uint32_t tx_queue = 128) noexcept;

  io::slot_awaiter<read_ops> receive(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), h_.fd(), t};
  }
  io::result<void> try_transmit(vtr::lease l) noexcept;
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  // The interface's MTU as it was at open (it was always reported as 1500), at most 1500:
  // frame buffers are sized for that. No offloads: the TAP is opened without
  // IFF_VNET_HDR, so checksums are computed and checked by the stack (README).
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {.mtu = mtu_}; }

  struct stats_t {
    std::uint64_t tx_frames = 0, tx_dropped = 0, tx_errors = 0;
  };
  [[nodiscard]] const stats_t& stats() const noexcept { return *stats_; }

private:
  struct shared {
    stats_t stats;
    std::uint32_t in_flight = 0;
  };
  fd_handle h_;
  io::mac_address mac_{};
  std::uint32_t tx_queue_ = 0;
  std::uint16_t mtu_ = 1500;
  // Heap-allocated so in-flight completion hooks keep a stable pointer across moves.
  shared* shared_ = nullptr;
  stats_t* stats_ = nullptr;

public:
  tap_device(tap_device&& o) noexcept;
  tap_device& operator=(tap_device&& o) noexcept;
  ~tap_device();
};
static_assert(io::packet_device<tap_device>);

} // namespace vtr::uring
