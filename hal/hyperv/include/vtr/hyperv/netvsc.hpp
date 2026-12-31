// NetVSC: Hyper-V's synthetic network adapter, as an io::packet_device on one VMBus channel.
// Frames travel as RNDIS messages (netvsc_message.hpp), and netvsc_lane.hpp says how; this is
// the rest: the start, the end, and what the two sides say to each other besides. Decision 0202
// has the design, the sources, and what of [MS-RNDIS] the driver does not do.
//
// One core: the channel's. Its event loop polls the bus, the interrupts, then this device,
// whose poll() alone reads the channel. One receive at a time.
//
// A host that has said nothing for a while is asked whether it still answers (RNDIS's
// KEEPALIVE). If it says nothing for as long again, or says no, that ends the device.
//
// What the host has not given back is not released: not on failure, nor by the destructor,
// which drops such leases: what they came from must live as long as the program. stop() is what
// gets back all that the host lets go of, also after a rescind; what it lets go of later, the bus
// releases then.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/detail/condition_wait.hpp>
#include <vtr/hyperv/netvsc_lane.hpp>
#include <vtr/hyperv/netvsc_message.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// The largest receive buffer: older hosts take no more.
inline constexpr std::size_t netvsc_receive_buffer_max = std::size_t{15} << 20;

// The memory of a running device, every lease's whole storage and page aligned. The host uses
// the first three. stop() gives it back.
struct netvsc_memory {
  lease rings;          // both rings, as vmbus::open takes them
  lease receive_buffer; // received frames: the host divides it, into 2 KiB or so for each
  lease work;           // netvsc_slots::work_bytes: what the host reads of the device's own
  lease records;        // netvsc_slots::record_bytes: what it never sees
};

// How many records of each kind the device keeps, and the memory they take.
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

// How to start the device.
struct netvsc_config {
  std::uint32_t vp;                                 // this core: vp_index()
  std::size_t out_ring_bytes;                       // as open_options has it
  netvsc_slots slots;                               // netvsc_slots::most, or fewer
  std::uint16_t mtu = 1500;                         // asked for; the host may lower it to 1500
  time::duration reply_timeout = time::seconds(10); // each answer
  time::duration drain_timeout = time::seconds(1);  // stop(): each thing it says to the host
  // How long the host may say nothing before it is sent a keepalive, and then until the device
  // is given up. Each may take a quarter longer. 5 s is what [MS-RNDIS] has for USB.
  time::duration keepalive_idle = time::seconds(5);
  // start() panics on what this refuses.
  [[nodiscard]] bool valid() const noexcept {
    return mtu >= 1500 && mtu <= netvsc_mtu_max && reply_timeout.ns > 0 && drain_timeout.ns > 0 &&
           keepalive_idle.ns >= time::milliseconds(1).ns && slots.sends != 0 &&
           slots.received != 0 && slots.transfers >= 2;
  }
};

// One network adapter with one channel, whose lane it is: receive(), try_transmit(), poll() and
// the counters are the lane's. A tagged frame (802.1Q) is given and taken with its tag in place.
class netvsc : public netvsc_lane<netvsc> {
public:
  // All three are destroyed after the object, which gives the bus what the host still has.
  netvsc(exec::executor& executor, vmbus& bus, vmbus_interrupts& interrupts) noexcept;
  // No coroutine waits on the device. Without a stop() before, the bus has what the host had, and
  // releases it once the host has let go; but frames being sent are dropped, never released.
  ~netvsc();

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
  // channel and does not say that it let go of the memory keeps it: those leases and the records'
  // are empty, and the bus releases them, with the frames that were being sent, when the host lets
  // go: when it answers after all, or the machine has left the bus.
  // Throws: `io_failure` (`host_timeout`): the host did not let go of a channel it still
  // offers. The device cannot be used again until it has, and another stop() then returns the
  // rest: once no memory is withheld (vmbus::withheld_pages), as after vmbus::disconnect.
  // `out_of_space` without memory for its frames: then nothing has begun.
  // The same state, and no throw, when `token` ends it.
  task<netvsc_memory> stop(io::cancel_token token = {});
  // Whether it is new or was stopped, so that it can be started.
  [[nodiscard]] bool idle() const noexcept { return stage_ == stage::idle; }
  // Whether stop() ended without the memory, as the host had not let go of it.
  [[nodiscard]] bool lost() const noexcept { return stage_ == stage::lost; }

  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {.mtu = mtu_}; }

  // Whether the virtual switch is connected, as the host last said; false once the device
  // ended. Frames sent while it is not are the host's to drop.
  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  [[nodiscard]] nvsp_version version() const noexcept { return version_; }

private:
  friend class netvsc_lane<netvsc>;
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
  void lay_out(netvsc_slots slots) noexcept;
  void reset() noexcept;

  // netvsc_data.cpp: the adapter's own messages.
  void ask_nvsp(const nvsp_message& message) noexcept;
  void tell_nvsp(const nvsp_message& message) noexcept;
  void ask_rndis(std::size_t bytes, std::optional<rndis_type> reply) noexcept;
  std::span<std::byte> own_area(const own_message& which) const noexcept;
  bool settled() const noexcept;
  bool quiet() const noexcept;
  void answer_keepalive() noexcept;
  void watch_host() noexcept;
  void unwatch_host() noexcept;
  void arm_tick() noexcept;
  void on_tick() noexcept;
  void send_keepalive() noexcept;
  std::uint64_t next_transaction() noexcept;

  // For the lane, which says when.
  void heard() noexcept { heard_ = true; }
  void on_control(std::uint32_t offset, std::uint32_t bytes) noexcept;
  void on_own_completion(std::uint64_t transaction, const nvsp_message& message,
                         bool good) noexcept;
  void caught_up() noexcept;
  void speak() noexcept;
  void served() noexcept;
  void ended() noexcept;

  exec::executor* ex_;
  vmbus* bus_;
  vmbus_interrupts* interrupts_;
  detail::condition_list waits_; // start() and stop()

  bool initialized_ = false; // RNDIS is, so it is owed a HALT
  bool link_up_ = false;
  netvsc_config config_{};
  nvsp_version version_{};
  std::size_t version_index_ = 0;
  std::uint32_t offer_ = 0; // the serial of the one it was started on
  io::mac_address mac_;

  std::optional<std::uint32_t> receive_gpadl_;
  std::uint32_t receive_capacity_ = 0;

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
};
static_assert(io::packet_device<netvsc> && io::event_source<netvsc>);

} // namespace vtr::hyperv
