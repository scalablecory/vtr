// NetVSC: Hyper-V's synthetic network adapter, as an io::packet_device on one VMBus channel.
// Frames travel as RNDIS messages (netvsc_message.hpp). Decision 0202 has the design, the
// sources, and what of [MS-RNDIS] the driver does not do.
//
// One core: the channel's. Its event loop polls the bus, the interrupts, then this device,
// whose poll() alone reads the channel. One receive at a time.
//
// Sending copies nothing: the host reads the frame where it is, so the lease is the device's
// until the host completes the packet. Receiving copies once: the host writes frames to a
// buffer shared with it for good, where it could change them at any time, so a message's
// header is copied out, then checked, and the frame is copied to the caller's lease.
//
// A host that has said nothing for a while is asked whether it still answers (RNDIS's
// KEEPALIVE). If it says nothing for as long again, or says no, that ends the device.
//
// What the host has not given back is never released: not on failure, nor by the destructor,
// which drops such leases: what they came from must live as long as the program. stop() is what
// gets back all that the host lets go of, also after a rescind.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/detail/condition_wait.hpp>
#include <vtr/hyperv/netvsc_error.hpp>
#include <vtr/hyperv/netvsc_message.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// The largest MTU, and the largest receive buffer: older hosts take no more.
inline constexpr std::uint16_t netvsc_mtu_max = 9000;
inline constexpr std::size_t netvsc_receive_buffer_max = std::size_t{15} << 20;

// The memory the host uses while the device runs, every lease's whole storage and page
// aligned. stop() gives it back.
struct netvsc_memory {
  lease rings;          // both rings, as vmbus::open takes them
  lease receive_buffer; // received frames: the host divides it, into 2 KiB or so for each
  lease work;           // netvsc_work_bytes: what the host reads of the device's own
};
constexpr std::size_t netvsc_work_bytes(std::size_t sends) noexcept {
  return (sends + 2) * rndis_request_bytes; // the header of each, and two control messages
}

// A frame on its way out. The members of this and of the next two are the device's.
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

// Memory for the device's own records, which the host never sees.
struct netvsc_slots {
  std::span<netvsc_send> sends;         // frames that can be on their way out
  std::span<netvsc_received> received;  // frames that can wait for a receive()
  std::span<netvsc_transfer> transfers; // packets those are from, and one more
  std::span<std::byte> packet;          // the longest packet from the host
};
// The same as an object.
template <std::size_t Sends = 60, std::size_t Received = 128, std::size_t Transfers = 65>
struct netvsc_storage {
  std::array<netvsc_send, Sends> sends;
  std::array<netvsc_received, Received> received;
  std::array<netvsc_transfer, Transfers> transfers;
  // A packet with 562 frames, more than any host is known to send in one.
  alignas(8) std::array<std::byte, 4608> packet;
  operator netvsc_slots() noexcept { return {sends, received, transfers, packet}; }
};

// How to start the device.
struct netvsc_config {
  std::uint32_t vp;                                 // this core: vp_index()
  std::size_t out_ring_bytes;                       // as open_options has it
  std::uint16_t mtu = 1500;                         // asked for; the host may lower it to 1500
  time::duration reply_timeout = time::seconds(10); // each answer
  time::duration drain_timeout = time::seconds(1);  // stop(): each thing it says to the host
  // How long the host may say nothing before it is sent a keepalive, and then until the device
  // is given up. Each may take a quarter longer. 5 s is what [MS-RNDIS] has for USB.
  time::duration keepalive_idle = time::seconds(5);
  // start() panics on what this refuses.
  [[nodiscard]] bool valid() const noexcept {
    return mtu >= 1500 && mtu <= netvsc_mtu_max && reply_timeout.ns > 0 && drain_timeout.ns > 0 &&
           keepalive_idle.ns >= time::milliseconds(1).ns;
  }
};

// Counters. Every frame lost here is in one of them.
struct netvsc_stats {
  std::uint64_t received = 0, sent = 0;
  std::uint64_t receive_dropped = 0;   // no slot to remember it in, or stopping
  std::uint64_t receive_too_long = 0;  // for the lease it was to go in
  std::uint64_t receive_malformed = 0; // messages, or what a packet says of them
  std::uint64_t send_full = 0;         // refused with no_buffer_space
  std::uint64_t send_failed = 0;       // completed by the host with an error
  std::uint64_t unexpected = 0;        // packets and control messages that answer nothing
  std::uint64_t called_invalid = 0;    // messages of the device's that the host could not use
  std::uint64_t keepalives = 0;        // sent to a host that said nothing
};

// One network adapter. Not moved: the bus and the interrupts hold its channel's address.
class netvsc {
public:
  // All outlive the object. The slots are nothing else's.
  netvsc(exec::executor& executor, vmbus& bus, vmbus_interrupts& interrupts,
         netvsc_slots slots) noexcept;
  // No coroutine waits on the device. Without a stop() before, everything the host had is
  // dropped, never released, but for what the bus can still take back.
  ~netvsc();
  netvsc(const netvsc&) = delete;
  netvsc& operator=(const netvsc&) = delete;

  // Opens the adapter behind `offer` and sets it up, ready for frames. False if canceled.
  // After anything but true, stop() returns the memory, except what the bus was given and has
  // not handed over: it releases that itself, once the host has let go of it. So if sharing
  // the receive buffer was canceled or failed, stop() returns an empty lease for it, and if
  // the channel could not even be opened, stop() has nothing to do.
  // Throws: what vmbus::open and share throw; `invalid_argument` (`bad_shared_memory`) for
  // memory of the wrong size or alignment; `io_failure`: `host_timeout`, what broke the
  // channel, or netvsc_error's `no_version`, `refused` and `halted`; `protocol_failure`
  // (`netvsc_error::bad_reply`); `state_conflict` (`channel_in_use`) unless the device is
  // new or was stopped.
  task<bool> start(channel_offer offer, netvsc_memory memory, netvsc_config config,
                   io::cancel_token token = {});

  // Ends the device, whatever state it is in, and returns the memory (empty leases if it was
  // not started). From the call on, receives and transmits are refused as `closed`, and
  // frames not yet taken are dropped. It can be started again. Takes a few drain_timeouts and
  // reply_timeouts at worst, and rescind_linger after a rescind. A host that has withdrawn the
  // channel and does not say that it let go of the memory keeps it: those leases are empty,
  // and frames being sent are dropped, never released.
  // Throws: `io_failure` (`host_timeout`): the host did not let go of a channel it still
  // offers. The device cannot be used again, and the memory of what the host still has is lost
  // to it, frames being sent included.
  task<netvsc_memory> stop();

  // --- io::packet_device ---------------------------------------------------------------
  // A tagged frame (802.1Q) is given and taken with its tag in place.

  class receive_awaiter;
  // Throws, from the await: `io_failure` with what ended the device: what broke the channel,
  // `host_timeout` or netvsc_error's `refused` after a keepalive, or its `halted`;
  // `state_conflict` (closed) if stopped. Values: canceled; message_too_long, the frame
  // dropped.
  [[nodiscard]] receive_awaiter receive(lease buffer, io::cancel_token token = {}) noexcept;

  // no_buffer_space, a value, when every slot is in use or the ring is full.
  // Throws: `invalid_argument` for an empty frame or one over the MTU; `io_failure` with what
  // ended the device; `state_conflict` (closed) if it is not running.
  io::outcome<void> try_transmit(lease frame);

  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {.mtu = mtu_}; }

  // For the event loop, after the bus and the interrupts.
  bool poll() noexcept;

  // --- the rest ------------------------------------------------------------------------
  // Whether the virtual switch is connected, as the host last said; false once the device
  // ended. Frames sent while it is not are the host's to drop.
  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  // Whether frames are taken: start() succeeded, and nothing has ended the device since, as far
  // as the last poll() saw.
  [[nodiscard]] bool running() const noexcept { return stage_ == stage::running && !failed_; }
  // Says what ended the device, until stop(). Returns if nothing did.
  // Throws: `io_failure`, as receive() does.
  void check() const;
  [[nodiscard]] nvsp_version version() const noexcept { return version_; }
  [[nodiscard]] const netvsc_stats& stats() const noexcept { return stats_; }
  // Frames the host has not completed.
  [[nodiscard]] std::size_t sending() const noexcept { return sending_; }

private:
  // lost: stop() failed.
  enum class stage : std::uint8_t { idle, starting, running, stopping, lost };
  // What start() waits for, in order: each is answered before the next is asked.
  enum class step : std::uint8_t {
    version,
    receive_buffer,
    initialize,
    address,
    frame_size,
    link,
    offloads,
    filter,
    done,
  };
  // How stop() takes leave.
  enum class goodbye : std::uint8_t { drain, filter, halt, revoke, done };
  enum class sent : std::uint8_t { yes, full, failed };
  // What ended the device: what broke the channel or silenced the host or, if that is empty,
  // what the host said.
  struct ending {
    std::optional<error> channel = {};
    netvsc_error said = netvsc_error::halted;
    bool farewell = false;           // the channel still works, so stop() takes leave on it
    [[noreturn]] void raise() const; // as `io_failure`
  };
  // Where a keepalive of the device's own is.
  enum class probe : std::uint8_t {
    none,
    due,   // to be sent when it can be
    asked, // sent; not answered, or not delivered if reply_type_ is empty
  };
  struct tick_timer : exec::timer {
    netvsc* owner = nullptr;
  };
  // A message of the device's own that the host reads from work_, until it completes it.
  struct own_message {
    std::uint64_t transaction = 0; // 0: none is with the host
    bool refused = false;          // completed with an error
  };

  // netvsc.cpp: starting and stopping.
  void begin(step what) noexcept;
  step finish(step what);
  bool begin(goodbye what) noexcept;
  step finish_version();
  void finish_receive_buffer();
  std::uint32_t reply_number() const;
  void reset() noexcept;

  // netvsc_data.cpp: the channel.
  void ask_nvsp(const nvsp_message& message) noexcept;
  void tell_nvsp(const nvsp_message& message) noexcept;
  void ask_rndis(std::size_t bytes, std::optional<rndis_type> reply) noexcept;
  std::span<std::byte> own_area(const own_message& which) const noexcept;
  bool settled() const noexcept;
  bool quiet() const noexcept;
  bool serve() noexcept;
  bool deliver() noexcept;
  void handle(const incoming_packet& packet) noexcept;
  void on_completion(const incoming_packet& packet) noexcept;
  void on_transfer(const incoming_packet& packet) noexcept;
  bool on_range(std::uint32_t offset, std::uint32_t bytes, std::uint32_t transfer,
                bool control) noexcept;
  void on_control(std::uint32_t offset, std::uint32_t bytes) noexcept;
  bool complete_transfers() noexcept;
  void owe(std::uint32_t transfer) noexcept;
  void ask_for_room() noexcept;
  void answer_keepalive() noexcept;
  void watch_host() noexcept;
  void unwatch_host() noexcept;
  void arm_tick() noexcept;
  void on_tick() noexcept;
  void send_keepalive() noexcept;
  void frame_done(const netvsc_received& frame, bool good) noexcept;
  void drop_received() noexcept;
  std::optional<io::completion<std::size_t>> take(lease& buffer) noexcept;
  sent send(const outgoing_packet& packet) noexcept;
  sent send_rndis(std::uint64_t transaction, std::span<const std::byte> header,
                  std::span<const std::byte> front, std::span<const std::byte> rest,
                  bool control) noexcept;
  std::uint64_t next_transaction() noexcept;
  void end(ending why) noexcept;
  void fail(error why) noexcept { end({.channel = why}); }
  void fail(const failure& why) noexcept;

  exec::executor* ex_;
  vmbus* bus_;
  vmbus_interrupts* interrupts_;
  netvsc_slots slots_;
  vmbus_channel channel_;
  detail::condition_list waits_; // start() and stop()
  receive_awaiter* waiter_ = nullptr;

  stage stage_ = stage::idle;
  std::optional<ending> failed_; // for good, until stop()
  bool initialized_ = false;     // RNDIS is, so it is owed a HALT
  bool link_up_ = false;
  bool again_ = false; // room was made in the ring since a packet did not fit
  netvsc_config config_{};
  nvsp_version version_{};
  std::size_t version_index_ = 0;
  std::uint32_t offer_ = 0; // the serial of the one it was started on
  io::mac_address mac_;
  std::uint16_t mtu_ = 1500;

  lease work_;
  std::optional<std::uint32_t> receive_gpadl_;
  const std::byte* receive_buffer_ = nullptr;
  std::uint32_t receive_capacity_ = 0;
  std::uint32_t receive_bytes_ = 0; // what the host uses of it: 0 until it has divided it
  std::uint32_t section_bytes_ = 0; // the most one range may cover

  // The question under way, and its answer. There is one at a time (settled()).
  std::uint64_t nvsp_transaction_ = 0;   // 0: none
  std::optional<rndis_type> reply_type_; // of the RNDIS reply still to come
  own_message request_, keepalive_;
  std::uint32_t request_id_ = 0;
  std::uint32_t keepalive_id_ = 0; // of the host's keepalive, while it is due an answer
  bool keepalive_due_ = false;
  std::uint64_t own_transactions_ = 0; // counts them
  nvsp_message nvsp_reply_;
  rndis_control reply_; // `value` refers to reply_bytes_
  std::array<std::byte, 32> reply_bytes_{};

  // The silence of the host, in ticks: quarters of keepalive_idle.
  tick_timer tick_;        // armed while the device runs and has not failed
  bool ticked_ = false;    // since the last poll that read all there was
  bool heard_ = false;     // a message came from the host since the last tick
  std::uint8_t quiet_ = 0; // ticks without one, since that or since the last keepalive
  probe probe_ = probe::none;

  // Lists of slots: the index of the first, or the number of slots if there is none.
  std::uint32_t free_send_ = 0, free_transfer_ = 0, owed_transfer_ = 0;
  std::size_t sending_ = 0;
  std::size_t received_first_ = 0, received_count_ = 0; // slots_.received as a ring
  std::size_t transfers_used_ = 0;
  netvsc_stats stats_;
};

// One receive. Not moved.
class netvsc::receive_awaiter {
public:
  receive_awaiter(netvsc& device, lease buffer, io::cancel_token token) noexcept
      : device_(&device), result_{std::unexpected(io::error::canceled), std::move(buffer)},
        token_(token) {}
  receive_awaiter(const receive_awaiter&) = delete;
  receive_awaiter& operator=(const receive_awaiter&) = delete;
  ~receive_awaiter() {
    if (device_->waiter_ == this)
      device_->waiter_ = nullptr;
  }
  bool await_ready() noexcept;
  void await_suspend(std::coroutine_handle<> handle) noexcept;
  io::completion<std::size_t> await_resume();

private:
  friend class netvsc;
  struct cancel_type : io::cancel_registration {
    receive_awaiter* owner = nullptr;
  };
  bool finish() noexcept; // whether there is a result now

  netvsc* device_;
  io::completion<std::size_t> result_;
  io::cancel_token token_;
  cancel_type cancel_;
  std::coroutine_handle<> handle_;
  std::optional<ending> failed_;
  bool canceled_ = false;
};

inline netvsc::receive_awaiter netvsc::receive(lease buffer, io::cancel_token token) noexcept {
  return {*this, std::move(buffer), token};
}
static_assert(io::packet_device<netvsc> && io::event_source<netvsc>);

} // namespace vtr::hyperv
