// A lane of Hyper-V's network adapter: one VMBus channel, the frames on their way over it in
// both directions, and their counts. It belongs to one core, which alone reads and writes the
// channel. netvsc.hpp has the adapter, which is a lane as well: that of its first channel,
// over which the adapter's own messages go too.
//
// Sending copies nothing: the host reads the frame where it is, so the lease is the lane's
// until the host completes the packet. Receiving copies once: the host writes frames to a
// buffer shared with it for good, where it could change them at any time, so a message's
// header is copied out, then checked, and the frame is copied to the caller's lease.
//
// Decision 0202 has the messages and their sources, decision 0292 the lanes.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/netvsc_error.hpp>
#include <vtr/hyperv/netvsc_message.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/packet.hpp>

namespace vtr::hyperv {

// The largest MTU: older hosts take no more.
inline constexpr std::uint16_t netvsc_mtu_max = 9000;

// A frame on its way out. The members of this and of the next two are the lane's.
struct netvsc_send {
  lease frame;
  std::uint32_t generation = 0; // counts the slot's uses: half of the transaction id
  std::uint32_t next = 0;       // free slots: a list
  bool busy = false;            // the host has it
};
// A received frame nobody has taken yet: its message, in the receive buffer.
struct netvsc_received {
  std::uint32_t offset = 0, bytes = 0;
  std::uint32_t transfer = 0; // the packet it came in
};
// A packet of received frames, whose part of the receive buffer the host gets back when the
// packet is completed.
struct netvsc_transfer {
  std::uint64_t transaction = 0;
  std::uint32_t frames_left = 0; // none: to be completed
  std::uint32_t status = 0;      // for the completion
  std::uint32_t next = 0;        // free slots, and those to be completed: lists
};

// How many records of each kind a lane keeps, and the memory they take.
struct netvsc_slots {
  std::size_t sends = 0;     // frames that can be on their way out
  std::size_t received = 0;  // frames that can wait for a receive()
  std::size_t transfers = 0; // packets those are from, and one more

  // As many as the other memory can ever have in it: the smallest packets that fill the ring
  // out, and a frame in each part of the receive buffer, which hold one of the MTU at least.
  // Then no frame is lost for want of a slot, unless the host puts several in one part.
  static constexpr netvsc_slots most(std::size_t out_ring_bytes, std::size_t receive_bytes,
                                     std::uint16_t mtu = 1500) noexcept {
    // The count of ranges, and two ranges of a page each: the header's and the frame's.
    constexpr std::size_t descriptor = 8 + 2 * 16;
    constexpr std::size_t smallest = packet_bytes(descriptor, sizeof(nvsp_message));
    const std::size_t parts =
        receive_bytes / (mtu + rndis_packet_bytes + io::ethernet_header_bytes);
    return {.sends = (out_ring_bytes - shared_page_bytes) / smallest,
            .received = parts,
            .transfers = parts + 1};
  }
  // The header of each frame sent, and two control messages.
  [[nodiscard]] constexpr std::size_t work_bytes() const noexcept {
    return (sends + 2) * rndis_request_bytes;
  }
  [[nodiscard]] constexpr std::size_t record_bytes() const noexcept {
    return sends * sizeof(netvsc_send) + transfers * sizeof(netvsc_transfer) + longest_packet +
           received * sizeof(netvsc_received);
  }
  // The longest packet of the host's: one with 562 frames, more than any host is known to
  // send in one.
  static constexpr std::size_t longest_packet = 4608;
};

// Counters. Every frame lost here is in one of them.
struct netvsc_stats {
  std::uint64_t received = 0, sent = 0;
  std::uint64_t receive_dropped = 0;   // no record left for it, or stopping
  std::uint64_t receive_too_long = 0;  // for the lease it was to go in
  std::uint64_t receive_malformed = 0; // messages, or what a packet says of them
  std::uint64_t send_full = 0;         // refused with no_buffer_space
  std::uint64_t send_failed = 0;       // completed by the host with an error
  std::uint64_t unexpected = 0;        // packets and control messages that answer nothing
  std::uint64_t called_invalid = 0;    // messages of the device's that the host could not use
  std::uint64_t keepalives = 0;        // sent to a host that said nothing
};

// One lane, the base of `Owner`, which starts and ends it. The owner has these, for the lane:
//   heard()                       a message came from the host
//   on_control(offset, bytes)     a control message lies there in the receive buffer
//   on_own_completion(transaction, message, good)   of a packet that was no frame
//   caught_up()                   poll() has read all there was
//   speak()                       the time to send messages of its own
//   served()                      the end of a poll() that read the channel
//   ended()                       failed_ is set, for good
// Not moved: the bus and the interrupts hold its channel's address.
template <class Owner>
class netvsc_lane {
public:
  netvsc_lane(const netvsc_lane&) = delete;
  netvsc_lane& operator=(const netvsc_lane&) = delete;

  class receive_awaiter;
  // Throws, from the await: `io_failure` with what ended the device: what broke the channel,
  // `host_timeout` or netvsc_error's `refused` after a keepalive, or its `halted`;
  // `state_conflict` (closed) if stopped. Values: canceled; message_too_long, the frame
  // dropped.
  [[nodiscard]] receive_awaiter receive(lease buffer, io::cancel_token token = {}) noexcept;

  // The next frame that has come, without a wait: as receive(), and nothing when there is none.
  // What ended the device is not said here (check()). Not while a receive() waits.
  [[nodiscard]] std::optional<io::completion<std::size_t>> try_receive(lease& buffer) noexcept {
    return stage_ == stage::running ? take(buffer) : std::nullopt;
  }

  // no_buffer_space, a value, when every slot is in use or the ring is full.
  // Throws: `invalid_argument` for an empty frame or one over the MTU; `io_failure` with what
  // ended the device; `state_conflict` (closed) if it is not running.
  io::outcome<void> try_transmit(lease frame);

  // For the event loop, after the bus and the interrupts.
  bool poll() noexcept;

  // Whether frames are taken: start() succeeded, and nothing has ended the device since, as far
  // as the last poll() saw.
  [[nodiscard]] bool running() const noexcept { return stage_ == stage::running && !failed_; }
  // Says what ended the device, until stop(). Returns if nothing did.
  // Throws: `io_failure`, as receive() does.
  void check() const;
  [[nodiscard]] const netvsc_stats& stats() const noexcept { return stats_; }
  // Frames the host has not completed.
  [[nodiscard]] std::size_t sending() const noexcept { return sending_; }
  // io::bounded_packet_device: whether so many frames more find a place, for which the ring counts
  // them with the most page ranges, two each for a frame and its header (as in kept_adapter.hpp).
  // True when it is not running, as try_transmit() then says why.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept {
    constexpr std::size_t largest = packet_bytes(8 + 4 * 16, sizeof(nvsp_message));
    return !running() || (sending_ + frames <= slots_.sends.size() &&
                          (sending_ + frames) * largest <= channel_.packet_max());
  }

protected:
  // lost: stop() failed.
  enum class stage : std::uint8_t { idle, starting, running, stopping, lost };
  enum class sent : std::uint8_t { yes, full, failed };
  // What ended the device: what broke the channel or silenced the host or, if that is empty,
  // what the host said.
  struct ending {
    std::optional<error> channel = {};
    netvsc_error said = netvsc_error::halted;
    bool farewell = false;           // the channel still works, so stop() takes leave on it
    [[noreturn]] void raise() const; // as `io_failure`
  };
  // The records, laid out in records_ when the lane starts.
  struct records_type {
    std::span<netvsc_send> sends;
    std::span<netvsc_received> received;
    std::span<netvsc_transfer> transfers;
    std::span<std::byte> packet; // the one being read
  };
  // Set in the transaction of a packet that is no frame.
  static constexpr std::uint64_t own_transaction = std::uint64_t{1} << 63;

  explicit netvsc_lane(exec::executor& executor) noexcept : channel_(executor) {}
  ~netvsc_lane() = default;

  // Makes the records in records_, which is large enough. They end with its use: none owns
  // anything once the frames are emptied. (detail/netvsc_records.hpp)
  void lay_out(netvsc_slots slots) noexcept;
  // Everything but the memory and the counters, as in a new lane.
  void reset_lane() noexcept;
  sent send(const outgoing_packet& packet) noexcept;
  sent send_rndis(std::uint64_t transaction, std::span<const std::byte> header,
                  std::span<const std::byte> front, std::span<const std::byte> rest,
                  bool control) noexcept;
  // Has the host interrupt when there is room for a packet of the owner's own.
  void ask_for_room() noexcept;
  void drop_received() noexcept;
  void end(ending why) noexcept;
  void fail(error why) noexcept { end({.channel = why}); }
  void fail(const failure& why) noexcept;

  records_type slots_; // in records_; empty while the device is idle
  vmbus_channel channel_;
  receive_awaiter* waiter_ = nullptr;

  stage stage_ = stage::idle;
  bool again_ = false;           // room was made in the ring since a packet did not fit
  std::uint16_t mtu_ = 1500;     // the most in a frame, without Ethernet's header
  std::optional<ending> failed_; // for good, until stop()

  lease work_, records_;
  const std::byte* receive_buffer_ = nullptr;
  std::uint32_t receive_bytes_ = 0; // what the host uses of it: 0 until it has divided it
  std::uint32_t section_bytes_ = 0; // the most one range may cover

  // Lists of slots: the index of the first, or the number of slots if there is none.
  std::uint32_t free_send_ = 0, free_transfer_ = 0, owed_transfer_ = 0;
  std::size_t sending_ = 0;
  std::size_t received_first_ = 0, received_count_ = 0; // slots_.received as a ring
  std::size_t transfers_used_ = 0;
  netvsc_stats stats_;

private:
  Owner& owner() noexcept { return static_cast<Owner&>(*this); }
  bool serve() noexcept;
  bool deliver() noexcept;
  void handle(const incoming_packet& packet) noexcept;
  void on_completion(const incoming_packet& packet) noexcept;
  void on_transfer(const incoming_packet& packet) noexcept;
  bool on_range(std::uint32_t offset, std::uint32_t bytes, std::uint32_t transfer,
                bool control) noexcept;
  bool complete_transfers() noexcept;
  void owe(std::uint32_t transfer) noexcept;
  void frame_done(const netvsc_received& frame, bool good) noexcept;
  std::optional<io::completion<std::size_t>> take(lease& buffer) noexcept;
};

// One receive. Not moved.
template <class Owner>
class netvsc_lane<Owner>::receive_awaiter {
public:
  receive_awaiter(netvsc_lane& lane, lease buffer, io::cancel_token token) noexcept
      : lane_(&lane), result_{std::unexpected(io::error::canceled), std::move(buffer)},
        token_(token) {}
  receive_awaiter(const receive_awaiter&) = delete;
  receive_awaiter& operator=(const receive_awaiter&) = delete;
  ~receive_awaiter() {
    if (lane_->waiter_ == this)
      lane_->waiter_ = nullptr;
  }
  bool await_ready() noexcept;
  void await_suspend(std::coroutine_handle<> handle) noexcept;
  io::completion<std::size_t> await_resume();

private:
  friend class netvsc_lane;
  struct cancel_type : io::cancel_registration {
    receive_awaiter* owner = nullptr;
  };
  bool finish() noexcept; // whether there is a result now

  netvsc_lane* lane_;
  io::completion<std::size_t> result_;
  io::cancel_token token_;
  cancel_type cancel_;
  std::coroutine_handle<> handle_;
  std::optional<ending> failed_;
  bool canceled_ = false;
};

template <class Owner>
netvsc_lane<Owner>::receive_awaiter netvsc_lane<Owner>::receive(lease buffer,
                                                                io::cancel_token token) noexcept {
  return {*this, std::move(buffer), token};
}

} // namespace vtr::hyperv
