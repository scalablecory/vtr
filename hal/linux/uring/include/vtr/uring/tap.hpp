// A Linux TAP device driven by the ring: a packet_device for running the native network
// stack as an ordinary process (the "Linux, native stack" composition). Opening a TAP needs
// CAP_NET_ADMIN, which a user+network namespace provides.
//
// Both devices belong to the ring they were opened on, which must outlive them. Transmits
// are fire and forget: the ring releases each frame's lease at its terminal completion.
// The destructor closes the descriptor and blocks in ring::wait until the transmits in
// flight have completed (their counters live on the heap). Sources: the kernel's
// Documentation/networking/tuntap.rst and include/uapi/linux/virtio_net.h.
#pragma once

#include <vtr/uring/net.hpp>

namespace vtr::uring {

// The plain TAP: io::packet_device, no offloads.
class tap_device {
public:
  tap_device() noexcept = default;
  // Attaches to (or creates) the TAP interface `name`. `mac` is the address the stack uses
  // on the link; it is distinct from the kernel-side interface's own address.
  static io::result<tap_device> open(ring& r, const char* name, io::mac_address mac,
                                     std::uint32_t tx_queue = 128) noexcept;

  // One frame read into the lease's spare region; the operation owns the lease until it
  // completes.
  io::slot_awaiter<read_ops> receive(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), h_.fd(), t};
  }
  // Queues the lease's active region as one frame and returns at once. no_buffer_space
  // (counted in tx_dropped, the lease freed) when `tx_queue` frames are in flight or the
  // ring has no slot or SQE; a write that fails later counts in tx_errors.
  io::result<void> try_transmit(vtr::lease l) noexcept;
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  // The interface's MTU as it was at open (it was always reported as 1500), at most 1500:
  // frame buffers are sized for that. No offloads: the TAP is opened without
  // IFF_VNET_HDR, so checksums are computed and checked by the stack (README).
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {.mtu = mtu_}; }

  // Frames queued, refused at try_transmit, and failed in the kernel.
  struct stats_t {
    std::uint64_t tx_frames = 0, tx_dropped = 0, tx_errors = 0;
  };
  [[nodiscard]] const stats_t& stats() const noexcept { return *stats_; }

private:
  // Written by try_transmit and by the completion hook of each transmit.
  struct shared {
    stats_t stats;
    std::uint32_t in_flight = 0; // transmits submitted and not yet completed
  };
  fd_handle h_; // the TAP descriptor and the ring it belongs to
  io::mac_address mac_{};
  std::uint32_t tx_queue_ = 0; // the most transmits in flight at once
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

// A TAP opened with IFF_VNET_HDR: every frame, both ways, follows a 12-byte virtio_net_hdr
// (TUNSETVNETHDRSZ), so frames go to the kernel with checksum and segmentation offload,
// the Linux implementation of io::segmenting_packet_device. TUNSETOFFLOAD
// is set to none: the kernel hands this device complete frames with their checksums
// computed, never a coalesced one, and the header on received frames is stripped. Frames
// sent:
//  - try_transmit: an unfragmented IPv4 TCP or UDP frame is marked NEEDS_CSUM (the
//    stack wrote the pseudo-header sum, capabilities().tx_checksum_offload); the kernel
//    completes it. Others go as they are.
//  - try_transmit_segmented: an IPv4 or IPv6 TCP frame (no IPv6 extension headers, no
//    IPv4 fragment, no CWR: as virtio-net's driver) goes with NEEDS_CSUM, gso_type TCPV4
//    or TCPV6, hdr_len and gso_size; the kernel cuts it where it needs to (its software
//    GSO when the frame is forwarded, or takes it whole into its own stack). Anything
//    else is refused with invalid_argument.
// Plain tap_device is unchanged: a composition that does not select this one carries none
// of it.
class segmenting_tap_device {
public:
  static constexpr std::uint32_t vnet_header = 12; // bytes of virtio_net_hdr per frame
  // The largest frame try_transmit_segmented takes: an Ethernet header and an IP packet of
  // 65,535 bytes.
  static constexpr std::uint32_t max_segmented_frame = 14 + 65535;

  segmenting_tap_device() noexcept = default;
  // As tap_device::open, with IFF_VNET_HDR. Receive buffers need 12 bytes more than the
  // largest frame (the header is read into them, then trimmed off).
  static io::result<segmenting_tap_device> open(ring& r, const char* name, io::mac_address mac,
                                                std::uint32_t tx_queue = 128) noexcept;

  // As tap_device's, plus frames sent for segmentation, unsegmented frames sent NEEDS_CSUM, and
  // reads too short to hold the header (completed with io_failure).
  struct stats_t {
    std::uint64_t tx_frames = 0, tx_dropped = 0, tx_errors = 0, tx_segmented = 0,
                  tx_csum_offloaded = 0, rx_short = 0;
  };

  // A receive: the read (header and frame), then the header trimmed off the lease's front.
  // The lease is read into after its active region, so pass it empty.
  class receive_awaiter {
  public:
    receive_awaiter(ring& r, vtr::lease l, int fd, io::cancel_token t, stats_t* s) noexcept
        : inner_(r, std::move(l), fd, t), stats_(s) {}
    bool await_ready() noexcept { return inner_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return inner_.await_suspend(h); }
    io::completion<std::size_t> await_resume() noexcept;

  private:
    io::slot_awaiter<read_ops> inner_;
    stats_t* stats_;
  };
  receive_awaiter receive(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), h_.fd(), t, stats_};
  }
  // As tap_device::try_transmit; also message_too_long for an empty frame or one over the
  // MTU (try_transmit) or max_segmented_frame (try_transmit_segmented), and
  // invalid_argument for a segment size of 0 or over 65535 or a frame the header cannot
  // describe (see the class comment).
  io::result<void> try_transmit(vtr::lease l) noexcept { return send(std::move(l), 0); }
  io::result<void> try_transmit_segmented(vtr::lease l, std::uint32_t segment_size) noexcept {
    if (segment_size == 0 || segment_size > 0xffff)
      return std::unexpected(io::error::invalid_argument);
    return send(std::move(l), segment_size);
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return {.mtu = mtu_, .tx_checksum_offload = true, .tso_max_frame = max_segmented_frame};
  }
  [[nodiscard]] const stats_t& stats() const noexcept { return *stats_; }

private:
  struct state; // tap.cpp: the counters and a header and iovec pair per frame in flight
  io::result<void> send(vtr::lease l, std::uint32_t segment_size) noexcept;
  fd_handle h_; // the TAP descriptor and the ring it belongs to
  io::mac_address mac_{};
  std::uint16_t mtu_ = 1500; // as tap_device's
  state* state_ = nullptr;   // heap: in-flight completions keep a stable pointer across moves
  stats_t* stats_ = nullptr;

public:
  segmenting_tap_device(segmenting_tap_device&& o) noexcept;
  segmenting_tap_device& operator=(segmenting_tap_device&& o) noexcept;
  ~segmenting_tap_device();
};
static_assert(io::segmenting_packet_device<segmenting_tap_device>);

} // namespace vtr::uring
