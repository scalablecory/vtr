// Hyper-V's network adapter with a channel for each core: a netvsc, on the first core, and a
// netvsc_further for each of the others. The host spreads what it receives over the channels by a
// table that this sets, so a connection's frames come to the core that has the connection; and
// each core sends on its own channel. Decision 0292 has the design and its sources.
//
// A program with one core uses netvsc, and pays nothing for this.
//
//   std::array<netvsc_further, 3> further = ...;       // for the cores 1, 2 and 3
//   netvsc_lanes nic(executor, bus, interrupts, further);
//   // each other core, once, on itself: further[core - 1].join({...}); its loop polls it
//   co_await nic.start(offer, memory, config, spread);
//   ... nic.lane_of(core): on whose channel the frames for that core come
//   co_await nic.stop();                               // each lane idle() some time after it
//
// The lanes start and end together: what ends one ends the adapter. A host that refuses further
// channels, or offers fewer, gets an adapter with those that it gives, and with none it is a
// netvsc. One that does not answer a question about them ends the start, and the next start on the
// same offer does not ask.
//
// Memory goes back when the host is done with it and no core uses it. stop() waits for each core
// to let go of its channel, for as long as that takes: a core that computes has the rings until
// it comes round (waits_for() says which one that is).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/netvsc_further.hpp>
#include <vtr/hyperv/netvsc_spread.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// How the further channels are started. The members without a default have to be given.
struct netvsc_spread_config {
  // Of the hash. The same at each start of a program, so that a connection stays with its core.
  // From entropy: who knows it can send every connection to one core.
  spread_key key;
  netvsc_slots slots;         // of each further lane
  std::size_t ring_bytes;     // of both its rings together, as vmbus::open takes them
  std::size_t out_ring_bytes; // of those, for what is sent
  // Memory for a further lane: page aligned, a multiple of the page's size, or an empty lease
  // when there is none; then that core goes without a lane.
  lease (*pages)(void* context, std::size_t bytes) noexcept;
  void* context;
  time::duration offers_timeout = time::seconds(1); // for all the channels that were promised
  // The cores that receive, by whose number the table is dealt out: the first and those after it.
  // The lanes of the others stay out. 0: as many as there are lanes.
  std::uint16_t cores = 0;
  // start() panics on what this refuses.
  [[nodiscard]] bool valid() const noexcept {
    return slots.sends != 0 && slots.received != 0 && slots.transfers >= 2 && pages != nullptr &&
           offers_timeout.ns > 0;
  }
};

// The adapter: on the first core, as a netvsc is. Its receive(), try_transmit() and counters are
// those of the first channel. Not moved.
class netvsc_lanes : private netvsc {
public:
  // All of these are destroyed after the object. Core k has further[k - 1].
  netvsc_lanes(exec::executor& executor, vmbus& bus, vmbus_interrupts& interrupts,
               std::span<netvsc_further> further = {}) noexcept
      : netvsc(executor, bus, interrupts), further_(further) {}
  // Has these further lanes from now on, in the place of none. Only before the first start().
  void takes(std::span<netvsc_further> further) noexcept {
    VTR_ASSERT(further_.empty() && idle() && !starting_);
    further_ = further;
  }
  // As ~netvsc. No core uses its lane then: after a stop(), or before any joined; it panics
  // otherwise. A core that sent frames polls its lane until idle() all the same, also after this;
  // the memory of that lane's records then goes with the netvsc_further.
  ~netvsc_lanes();

  // What `memory.work` holds at least: the device's own messages, and the table.
  static constexpr std::size_t work_bytes(netvsc_slots slots) noexcept {
    return (slots.work_bytes() + 7) / 8 * 8 + spread_request_bytes;
  }

  // As netvsc::start. First it waits, without a limit, until each core has joined or stays out
  // and the last adapter's frames are released. `memory` and `config` are for the first
  // channel; the receive buffer is for all.
  // Throws: as netvsc::start, and `host_timeout` for an answer about the further channels.
  task<bool> start(channel_offer offer, netvsc_memory memory, netvsc_config config,
                   netvsc_spread_config spread, io::cancel_token token = {});
  // As netvsc::stop, one at a time. A stop that was canceled before every core let go of its
  // channel returns nothing and leaves the adapter as it is, to be stopped again. The memory of a
  // further lane that the host keeps is released when it lets go, by the bus and by later
  // poll()s; until then the adapter starts with one channel.
  task<netvsc_memory> stop(io::cancel_token token = {});

  // For the event loop, after the bus and the interrupts: also after a stop(), while a lane is not
  // idle().
  bool poll() noexcept;

  // Where a stop() finds no memory for its frames: asks the cores for their channels, and closes
  // these once each has let go. Whether that is so; call it again until then. The first channel is
  // left for a later stop().
  [[nodiscard]] bool end_without_stop() noexcept;

  // Whether, after a stop(), no core has frames any more that the host may still read: each lane
  // is idle(), or will be at its core's next poll(). While one is not, only a leave of the bus
  // surely ends it.
  [[nodiscard]] bool lanes_returned() const noexcept;
  // All the cores have gone, each after its lane was idle(), and others may join(). The next
  // start() waits for them.
  void cores_left() noexcept;

  // The next five are for the first core only, which tells the others what they need of it.
  // How many further channels it runs with.
  [[nodiscard]] std::size_t further_channels() const noexcept { return served_; }
  // Whether the host spreads what it receives. If not, all of it comes on the first channel.
  [[nodiscard]] bool spreads() const noexcept { return spreads_; }
  // How many entries the host's table has, a power of two: with as many, net::receive_spread names
  // the core to which a frame comes. 0 if the host spreads nothing.
  [[nodiscard]] std::uint32_t spread_entries() const noexcept { return spreads_ ? entries_ : 0; }
  // The core on whose channel the frames for `core` come and go: itself if it has one. Fixed from
  // running() on until the next start().
  [[nodiscard]] std::uint16_t lane_of(std::uint16_t core) const noexcept;
  // The host's number of that channel, 0 for the first. Numbers can be left out.
  [[nodiscard]] std::uint16_t channel_of(std::uint16_t core) const noexcept;
  // The core that start() or the adapter's end waits for at the moment, if it waits for one.
  [[nodiscard]] std::optional<std::uint16_t> waits_for() const noexcept;

  using netvsc::capabilities;
  using netvsc::check;
  using netvsc::idle;
  using netvsc::link_up;
  using netvsc::lost;
  using netvsc::mac;
  using netvsc::receive;
  using netvsc::running;
  using netvsc::sending;
  using netvsc::stats;
  using netvsc::try_receive;
  using netvsc::try_transmit;
  using netvsc::version;

private:
  friend class netvsc; // calls what follows, by detail/netvsc_life.hpp

  // The steps for the further channels, in this order between the offloads and the filter: what
  // the host can do, the request for channels, their opening, and the table, once more without
  // UDP's ports if the host refuses it with them.
  static constexpr step asks_what = static_cast<step>(0x10);
  static constexpr step asks_for = static_cast<step>(0x11);
  static constexpr step opens_them = static_cast<step>(0x12);
  static constexpr step sets_table = static_cast<step>(0x13);
  static constexpr step sets_less = static_cast<step>(0x14);

  static constexpr bool several = true;
  static constexpr goodbye first_goodbye = goodbye::filter;
  static constexpr goodbye after(goodbye what) noexcept {
    switch (what) {
    case goodbye::filter:
      return goodbye::drain;
    case goodbye::drain:
      return goodbye::halt;
    case goodbye::halt:
      return goodbye::revoke;
    default:
      return goodbye::done;
    }
  }

  void begin(step what) noexcept;
  step finish(step what);
  bool begin(goodbye what) noexcept;
  static bool opens(step what) noexcept { return what == opens_them; }
  task<bool> open_further(io::cancel_token token);
  task<bool> open_lane(netvsc_further& lane, channel_offer offer, io::cancel_token token);
  step ready(step) const noexcept { return served_ == 0 ? step::filter : sets_table; }
  void unanswered(step what) noexcept;
  void set_table(bool udp) noexcept;
  void give_lanes() noexcept;
  void end_lanes() noexcept;
  [[nodiscard]] bool lanes_gone() const noexcept;
  void give_up(netvsc_further& lane) noexcept;
  void give_up_lanes() noexcept;
  static void clear(netvsc_further& lane) noexcept;
  [[nodiscard]] bool lanes_held() const noexcept;
  // The same of the lanes of this start: one that was held before it had it start alone.
  [[nodiscard]] bool lanes_closing() const noexcept { return !alone_ && lanes_held(); }
  [[nodiscard]] bool held(const netvsc_further& lane) const noexcept;
  [[nodiscard]] bool withheld() const noexcept;

  [[nodiscard]] bool alone(std::uint32_t serial) const noexcept;
  [[nodiscard]] static bool settled_in(const netvsc_further& lane) noexcept;
  [[nodiscard]] std::size_t offers_there() const noexcept;
  bool look() noexcept;
  bool look_at(netvsc_further& lane) noexcept;

  std::span<netvsc_further> further_;
  std::optional<netvsc_spread_config> spread_;
  guid instance_{};              // of the offer it was started on
  std::uint32_t asked_ = 0;      // how many further channels
  std::uint32_t given_ = 0;      // how many the host said that it gives, of those
  std::uint32_t since_ = 0;      // the first serial number that their offers can have
  std::uint32_t entries_ = 0;    // of the table
  std::uint32_t receive_id_ = 0; // the receive buffer's share, to ask for it after a lost stop
  std::size_t served_ = 0;       // lanes given to their cores by this start
  bool spreads_ = false;
  bool starting_ = false; // a start() is under way, also while stage_ says idle
  bool alone_ = false;    // this start asks for no further channel
  // The offer on which a question about the further channels had no answer: every other start on
  // it would end so too.
  std::optional<std::uint32_t> silent_on_;
  std::atomic<bool> go_ = false; // the lanes may send
};
static_assert(io::packet_device<netvsc_lanes> && io::event_source<netvsc_lanes>);

} // namespace vtr::hyperv
