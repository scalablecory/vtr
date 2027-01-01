// One of the further channels of a network adapter that has several (netvsc_lanes.hpp), with the
// core that it belongs to: an io::packet_device of that core's. Decision 0292.
//
// Two cores have a part in it. The first core is the adapter's: it opens the channel, gives it
// to this one, asks for it back, and closes it. "The core" here is the other one, which alone
// sends and receives. One atomic word, lane_state, says whose the rings and the records are, and
// each change of it is told to the other core with a ring, whether that one sleeps or not.
//
//   none      no channel, or this core goes without one
//   open      given to the core, which has not looked yet
//   attached  the core's
//   ending    the core's, which has been asked for it: it says goodbye, for a drain_timeout at most
//   detached  the first core's again; the frames that the host still has are nobody's yet
//   returned  the host is done with those: they are the core's to release
//
// A frame that was given to a lane is released by its core and by no other: it may come from a
// pool of that core's.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/buffer/lease.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/netvsc_lane.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// Whose a lane is, as above.
enum class lane_state : std::uint8_t { none, open, attached, ending, detached, returned };

// Wakes another core, so that its event loop goes round once more: from any core, at any time,
// also when that core is awake or gone. Its context outlives every lane that has it.
struct core_ring {
  void (*function)(void*) noexcept = nullptr;
  void* context = nullptr;
  void operator()() const noexcept { function(context); }
};

// What a core says of itself when it takes part.
struct lane_core {
  exec::executor* executor;     // both outlive its part
  vmbus_interrupts* interrupts; // of its own SynIC
  std::uint32_t vp;             // vp_index()
  core_ring ring;
};

// Made and destroyed on the first core, before and after the adapter. Its core has left by then,
// and polled it until idle(): the destructor panics otherwise. Not moved.
class netvsc_further : public netvsc_lane<netvsc_further> {
public:
  // `first` wakes the first core, whose executor is `executor`.
  netvsc_further(exec::executor& executor, core_ring first) noexcept
      : netvsc_lane(executor), first_(first) {}
  ~netvsc_further();

  // --- for its core ----------------------------------------------------------------------
  // The core can have a channel, once: its interrupts are enabled, and its loop calls poll() from
  // now until idle(), after a stop() of the adapter. An adapter does not start before every
  // core has said this or the next.
  void join(const lane_core& core) noexcept;
  // The core goes without: it has no interrupts, or fails before it could have them.
  void stay_out() noexcept;

  // For the event loop, after the interrupts. It takes the channel when it is given, and lets go
  // of it when asked.
  bool poll() noexcept;
  // Whether frames can be sent and received, as far as the last poll() saw.
  [[nodiscard]] bool running() const noexcept {
    return stage_ == stage::running && !failed_.has_value();
  }
  // Frames the host has not completed.
  [[nodiscard]] std::size_t sending() const noexcept {
    return state() == lane_state::none || state() == lane_state::open ? 0 : sending_;
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {.mtu = mtu_}; }
  // As netvsc_lane has it, and it counts the datagrams to a group.
  [[nodiscard]] std::optional<io::completion<std::size_t>> try_receive(lease& buffer) noexcept;
  // How many UDP datagrams to a multicast group try_receive() gave; as stats(), the core's. Whether
  // a host brings them on further channels is its own choice.
  [[nodiscard]] std::uint64_t to_groups() const noexcept { return to_groups_; }

  // --- for either ------------------------------------------------------------------------
  [[nodiscard]] lane_state state() const noexcept { return state_.load(std::memory_order_acquire); }
  // Whether the core has no part in it, and holds no frame of its own there.
  [[nodiscard]] bool idle() const noexcept { return state() == lane_state::none; }

private:
  friend class netvsc_lane<netvsc_further>;
  friend class netvsc_lanes;
  enum class presence : std::uint8_t { unknown, there, out };
  // What the first core gives with "open", which the core takes over with "attached".
  struct gift {
    lease work, records;
    netvsc_slots slots;
    std::uint16_t mtu = 0;
    io::mac_address mac;
    const std::byte* receive_buffer = nullptr;
    std::uint32_t receive_bytes = 0, section_bytes = 0;
    time::duration drain_timeout{};
    const std::atomic<bool>* go = nullptr; // whether frames may be sent
  };
  struct drain_timer : exec::timer {
    netvsc_further* owner = nullptr;
  };

  void attach() noexcept;
  bool wind_down() noexcept;
  void release_frames() noexcept;
  void change(lane_state to, const core_ring& tell) noexcept {
    state_.store(to, std::memory_order_release);
    tell();
  }

  // For the lane, which says when. No message but frames belongs on this channel.
  void heard() noexcept {}
  void on_control(std::uint32_t, std::uint32_t) noexcept { ++stats_.unexpected; }
  void on_own_completion(std::uint64_t, const nvsp_message&, bool) noexcept { ++stats_.unexpected; }
  void caught_up() noexcept { caught_up_ = true; }
  void speak() noexcept {}
  void served() noexcept {}
  void ended() noexcept;

  // Both cores': the state, whether failed_ is set and why, and the core's word about itself.
  std::atomic<lane_state> state_ = lane_state::none;
  std::atomic<bool> broken_ = false;
  std::atomic<presence> presence_ = presence::unknown;
  core_ring first_;
  lane_core core_{}; // written once, before presence_

  // The core's, from "attached" to "detached".
  drain_timer drain_;
  const std::atomic<bool>* go_ = nullptr;
  time::duration drain_timeout_{};
  io::mac_address mac_;
  bool caught_up_ = false; // the last poll() has read all there was
  bool late_ = false;      // drain_timeout is over
  bool owes_ = false;      // it left with a packet of the host's not completed
  std::uint64_t to_groups_ = 0;

  // The first core's.
  gift gift_;
  std::uint16_t number_ = 0; // the channel's
  bool opened_ = false;      // the channel is, and was not given up since
  bool given_up_ = false;    // the bus has the memory that the host may still use
};
static_assert(io::bounded_packet_device<netvsc_further> && io::event_source<netvsc_further>);

} // namespace vtr::hyperv
