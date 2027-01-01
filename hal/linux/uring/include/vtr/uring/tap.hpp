// A Linux TAP device driven by the ring: a packet_device for running the native network
// stack as an ordinary process (the "Linux, native stack" composition). Opening a TAP needs
// CAP_NET_ADMIN, which a user+network namespace provides.
//
// Both devices belong to the ring they were opened on, which must outlive them. Transmits
// are fire and forget: the ring releases each frame's lease at its terminal completion.
// The destructor closes the descriptor and blocks in ring::wait until the transmits in
// flight have completed (their counters live on the heap). Receives and try_transmit throw
// as concepts.hpp's packet_device says (decision 0096; the README's Errors). Sources: the
// kernel's Documentation/networking/tuntap.rst and include/uapi/linux/virtio_net.h.
#pragma once

#include <vtr/io/packet.hpp>
#include <vtr/uring/net.hpp>

namespace vtr::uring {

namespace detail {
// A TAP's read: read_ops whose read canceled by the descriptor's close is closed. It
// returns every code; the device's receive awaiter notes a failed device, then throws
// (io::packet_received).
struct tap_read_ops : read_ops {
  static result_type finish(ring& r, ring::table_type::slot& s) noexcept {
    return closed_not_canceled(read_ops::finish(r, s), s);
  }
};
} // namespace detail

// The plain TAP: io::packet_device, no offloads.
class tap_device {
  struct shared; // below

public:
  tap_device() noexcept = default;
  // Attaches to (or creates) the TAP interface `name`. `mac` is the address the stack uses
  // on the link; it is distinct from the kernel-side interface's own address.
  static io::result<tap_device> open(ring& r, const char* name, io::mac_address mac,
                                     std::uint32_t tx_queue = 128) noexcept;

  // A receive: one frame read into the lease's spare region; the operation owns the lease
  // until it completes. Throws (await_resume, the lease back in its pool first): what
  // io::raise_packet_failure throws for the read's code: `io_failure` for a failed read
  // (the interface deleted under the descriptor), after which the device is failed;
  // `state_conflict` (`closed`) for a read the descriptor's close ended.
  class receive_awaiter {
  public:
    receive_awaiter(ring& owner, vtr::lease buffer, int fd, io::cancel_token token,
                    shared* state) noexcept
        : inner_(owner, std::move(buffer), fd, token), state_(state) {}
    bool await_ready() noexcept { return inner_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> waiter) noexcept {
      return inner_.await_suspend(waiter);
    }
    io::completion<std::size_t> await_resume();

  private:
    io::slot_awaiter<detail::tap_read_ops> inner_;
    shared* state_;
  };
  receive_awaiter receive(vtr::lease buffer, io::cancel_token token = {}) noexcept {
    return {h_.owner(), std::move(buffer), h_.fd(), token, shared_};
  }
  // Queues the lease's active region as one frame and returns at once. no_buffer_space
  // (counted in tx_dropped, the lease freed) when `tx_queue` frames are in flight or the
  // ring has no slot or SQE; a write that fails later counts in tx_errors.
  // Throws (the lease freed during unwinding): `invalid_argument` for a frame
  // io::frame_fits refuses at the MTU; `io_failure` once the device has failed (a read or
  // write found the interface gone).
  io::outcome<void> try_transmit(vtr::lease frame);
  // io::bounded_packet_device: whether so many more may be in flight.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept {
    return shared_->failed || shared_->in_flight + frames <= tx_queue_;
  }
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
  // Written by try_transmit, the receive awaiter and the completion hook of each transmit.
  struct shared {
    stats_t stats;
    std::uint32_t in_flight = 0; // transmits submitted and not yet completed
    bool failed = false;         // a read or write found the interface gone: until destruction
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
static_assert(io::bounded_packet_device<tap_device>);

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
  struct state; // tap.cpp: the counters and a header and iovec pair per frame in flight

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
  // reads too short to hold the header (thrown as io_failure).
  struct stats_t {
    std::uint64_t tx_frames = 0, tx_dropped = 0, tx_errors = 0, tx_segmented = 0,
                  tx_csum_offloaded = 0, rx_short = 0;
  };

  // A receive: the read (header and frame), then the header trimmed off the lease's front.
  // The lease is read into after its active region, so pass it empty. Throws: as
  // tap_device::receive's, and `io_failure` (`io_failure`) for a read too short to hold the
  // header (counted in rx_short).
  class receive_awaiter {
  public:
    receive_awaiter(ring& owner, vtr::lease buffer, int fd, io::cancel_token token,
                    state* device) noexcept
        : inner_(owner, std::move(buffer), fd, token), state_(device) {}
    bool await_ready() noexcept { return inner_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> waiter) noexcept {
      return inner_.await_suspend(waiter);
    }
    io::completion<std::size_t> await_resume();

  private:
    io::slot_awaiter<detail::tap_read_ops> inner_;
    state* state_;
  };
  receive_awaiter receive(vtr::lease buffer, io::cancel_token token = {}) noexcept {
    return {h_.owner(), std::move(buffer), h_.fd(), token, state_};
  }
  // As tap_device::try_transmit (no_buffer_space a value, io_failure once failed). Throws:
  // `invalid_argument` for an empty frame or one over the MTU (io::frame_fits) or
  // max_segmented_frame (try_transmit_segmented), a segment size of 0 or over 65535, or a frame the
  // header cannot describe (see the class comment); the lease freed during unwinding.
  io::outcome<void> try_transmit(vtr::lease frame) { return send(std::move(frame), 0); }
  io::outcome<void> try_transmit_segmented(vtr::lease frame, std::uint32_t segment_size) {
    if (segment_size == 0 || segment_size > 0xffff)
      vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
    return send(std::move(frame), segment_size);
  }
  // As tap_device's.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept;
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return {.mtu = mtu_, .tx_checksum_offload = true, .tso_max_frame = max_segmented_frame};
  }
  [[nodiscard]] const stats_t& stats() const noexcept { return *stats_; }

private:
  io::outcome<void> send(vtr::lease frame, std::uint32_t segment_size);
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
static_assert(io::segmenting_packet_device<segmenting_tap_device> &&
              io::bounded_packet_device<segmenting_tap_device>);

} // namespace vtr::uring
