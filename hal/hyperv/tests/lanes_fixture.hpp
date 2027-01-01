// The network driver with several channels on the simulated switch port, in virtual time. One
// thread plays every core: the first runs the loop, and in each round of it every other core has
// a turn, unless the test keeps it still, as one that computes is. A core here notices what
// another did to its lane only if it was rung, and the memory knows which core runs.
#pragma once

#include "vmbus_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/hyperv/netvsc_lanes.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>

namespace model {

constexpr std::size_t pages_of(std::size_t bytes) { return (bytes + 4095) / 4096; }

// `Further` cores beside the first.
template <std::size_t Further = 3>
struct lanes_fixture : bus_fixture<24, 40> {
  hv::netvsc_slots slots{8, 24, 25}; // of the next start
  static constexpr std::size_t ring_bytes = 8 * std::size_t{4096};
  static constexpr std::uint32_t first_vp = 3; // core k's is k more

  // Core k, for k from 1.
  struct core_type {
    std::uint32_t number = 0;
    bool rung = false, still = false, gone = false, using_memory = false;
    hv::lane_state seen = hv::lane_state::none;
    std::uint64_t rings = 0;
  };
  struct others_type {
    lanes_fixture* world;
    bool poll() noexcept { return world->turn_cores(); }
  };
  struct adapter_type { // which a test may destroy while the loop runs
    lanes_fixture* world;
    bool poll() noexcept { return world->nic && world->nic->poll(); }
  };
  struct grant {
    const std::byte* at;
    std::size_t bytes;
  };

  netvsp port{host};
  std::array<core_type, Further> cores;
  bool first_rung = false;
  std::uint64_t first_rings = 0;
  std::array<hv::netvsc_further, Further> further =
      made(std::make_index_sequence<Further>()); // not moved, so made in place
  std::optional<hv::netvsc_lanes> nic;
  adapter_type adapter{this};
  others_type others{this};
  hv::netvsc_memory back;    // what the last stop() returned
  std::vector<grant> grants; // the lanes' own memory, in the order it was asked for
  std::size_t grants_left = ~std::size_t{0};
  // How the next start is asked for.
  vtr::time::duration reply_timeout = vtr::time::seconds(10), drain_timeout = vtr::time::seconds(1);
  std::uint16_t mtu = 1500;

  lanes_fixture() {
    host.add(port.device);
    memory.read_by_device = [this](std::span<const std::byte> part) { return port.reads(part); };
    for (std::size_t i = 0; i < Further; ++i)
      cores[i].number = static_cast<std::uint32_t>(i + 1);
    nic.emplace(ex, *bus, interrupts, further);
  }
  // Whatever a test did, a stop and a turn of each core get everything back.
  ~lanes_fixture() {
    if (nic) {
      for (core_type& core : cores)
        core.still = false;
      CHECK_EQ(stop(), std::string("ok"));
      settle();
      CHECK(all_idle());
    }
    nic.reset();
    back = {};
    if (bus->connected())
      CHECK_EQ(disconnect(), std::string("ok"));
    CHECK_EQ(memory.out, left_out);
  }
  int left_out = 0; // leases that a test expects to be gone, or to go with the lanes

  hv::netvsc_further& lane(std::uint32_t core) { return further[core - 1]; }
  void join(std::uint32_t core) {
    const acting as(*this, core);
    lane(core).join({&ex, &interrupts, first_vp + core, {&ring_core, &cores[core - 1]}});
  }
  void join_all() {
    for (std::uint32_t core = 1; core <= Further; ++core)
      join(core);
  }

  void run_all(vtr::task<void> work) {
    vtr::exec::run(ex, std::move(work), loop, *bus, interrupts, adapter, others);
  }
  void pass(vtr::time::duration span) { run_all(sleeping(ex, span)); }
  // Until what the first core left to the others is done, or 20 s are over.
  void settle() {
    for (int i = 0; i < 200 && !all_idle(); ++i)
      pass(vtr::time::milliseconds(100));
  }
  bool all_idle() const {
    return std::ranges::all_of(further, [](const auto& each) { return each.idle(); });
  }

  std::string start(vtr::io::cancel_token token = {}) {
    std::string said;
    run_all(starting(token, said));
    return said;
  }
  // Both begin what the test then lets go on by pass().
  void begin_start(std::string& out, vtr::io::cancel_token token = {}) {
    vtr::start_detached(starting(token, out));
  }
  void begin_stop(std::string& out, vtr::io::cancel_token token = {}) {
    vtr::start_detached(stopping(token, out));
  }
  std::string stop(vtr::io::cancel_token token = {}) {
    std::string said;
    run_all(stopping(token, said));
    return said;
  }
  // Starts with every core there: the ordinary way.
  std::string start_all() {
    join_all();
    return start();
  }

  // Sends a frame of `bytes` on a core's lane, from that core's memory.
  std::string send(std::uint32_t core, std::size_t bytes = 100, std::uint8_t seed = 1) {
    const acting as(*this, core);
    vtr::lease frame = memory.take_of(core, 1);
    fill(frame.append(static_cast<std::uint32_t>(bytes)), seed);
    try {
      const auto sent = core == 0 ? nic->try_transmit(std::move(frame))
                                  : lane(core).try_transmit(std::move(frame));
      return sent ? "sent" : std::string(vtr::to_string(sent.error()));
    } catch (const vtr::failure& failure) {
      return failure.what();
    }
  }
  // The frames that have come to a core, taken.
  std::vector<frame_bytes> take(std::uint32_t core) {
    const acting as(*this, core);
    std::vector<frame_bytes> out;
    for (;;) {
      vtr::lease buffer = memory.take_of(core, 1);
      const auto done = core == 0 ? nic->try_receive(buffer) : lane(core).try_receive(buffer);
      if (!done)
        return out;
      const std::span<const std::byte> bytes = done->buffer.bytes();
      out.emplace_back(bytes.begin(), bytes.end());
    }
  }
  static void fill(std::span<std::byte> out, std::uint8_t seed) {
    for (std::size_t i = 0; i < out.size(); ++i)
      out[i] = static_cast<std::byte>(seed + i * 7);
  }
  static frame_bytes frame(std::size_t bytes, std::uint8_t seed = 1) {
    frame_bytes out(bytes);
    fill(out, seed);
    return out;
  }
  // A frame comes on that channel, whatever the table says.
  void arrive_on(std::uint32_t channel, frame_bytes frame) {
    port.spread.only = channel;
    port.arrive(std::move(frame));
    port.spread.only.reset();
  }

  // The memory is told which core runs, for as long as this lives.
  struct acting {
    acting(lanes_fixture& of, std::uint32_t core)
        : memory(&of.memory), before(std::exchange(of.memory.core, core)) {}
    ~acting() { memory->core = before; }
    guest_memory* memory;
    std::uint32_t before;
  };

private:
  template <std::size_t... I>
  std::array<hv::netvsc_further, Further> made(std::index_sequence<I...>) {
    return {((void)I, hv::netvsc_further(ex, hv::core_ring{&ring_first, this}))...};
  }
  static void ring_first(void* context) noexcept {
    static_cast<lanes_fixture*>(context)->first_rung = true;
    ++static_cast<lanes_fixture*>(context)->first_rings;
  }
  static void ring_core(void* context) noexcept {
    auto& core = *static_cast<core_type*>(context);
    core.rung = true;
    ++core.rings;
  }

  bool turn_cores() noexcept {
    bool progress = false;
    for (core_type& core : cores)
      progress = turn(core) || progress;
    return progress;
  }
  bool turn(core_type& core) noexcept {
    hv::netvsc_further& own = lane(core.number);
    if (core.still || core.gone)
      return false;
    if (own.state() != core.seen && !std::exchange(core.rung, false))
      host.violations.emplace_back("a lane changed and its core was not rung");
    const acting as(*this, core.number);
    const hv::lane_state before = own.state();
    first_rung = false;
    // From the change to "attached" on, the core looks at all of this.
    if (before == hv::lane_state::open && !core.using_memory)
      use_memory(core);
    const bool progress = own.poll();
    core.seen = own.state();
    if (core.seen != hv::lane_state::attached && core.seen != hv::lane_state::ending &&
        std::exchange(core.using_memory, false))
      memory.done(core.number);
    if (core.seen != before && core.seen != hv::lane_state::attached && !first_rung)
      host.violations.emplace_back("a core changed its lane and did not ring the first");
    return progress;
  }
  void use_memory(core_type& core) {
    core.using_memory = true;
    for (std::uint32_t number = 1; number <= Further; ++number) {
      const host_channel* const channel = port.channel(number);
      if (channel == nullptr || !channel->open || channel->target_vp != first_vp + core.number)
        continue;
      const std::byte* const rings = host.shared(channel->gpadl, 0);
      const auto at = std::ranges::find(grants, rings, &grant::at);
      // The rings, the messages and the records were asked for together.
      for (auto each = at; each != grants.end() && each < at + 3; ++each)
        memory.in_use(core.number, {each->at, each->bytes});
    }
    memory.in_use(core.number, receive_buffer_);
  }

  static vtr::lease pages_for_lane(void* context, std::size_t bytes) noexcept {
    auto& self = *static_cast<lanes_fixture*>(context);
    CHECK_EQ(bytes % 4096, 0u);
    if (self.grants_left == 0)
      return {};
    --self.grants_left;
    vtr::lease out = self.memory.take(bytes / 4096);
    self.grants.push_back({out.storage(), bytes});
    return out;
  }
  static vtr::task<void> sleeping(vtr::exec::executor& ex, vtr::time::duration span) {
    (void)co_await ex.sleep_for(span);
  }
  vtr::task<void> starting(vtr::io::cancel_token token, std::string& out) {
    const hv::channel_offer offer = offered(hv::network_class);
    hv::netvsc_memory given{memory.take(8), memory.take(32),
                            memory.take(pages_of(hv::netvsc_lanes::work_bytes(slots))),
                            memory.take(pages_of(slots.record_bytes()))};
    receive_buffer_ = {given.receive_buffer.storage(), given.receive_buffer.capacity()};
    hv::netvsc_spread_config spread{.key = key(),
                                    .slots = slots,
                                    .ring_bytes = ring_bytes,
                                    .out_ring_bytes = ring_bytes / 2,
                                    .pages = &pages_for_lane,
                                    .context = this};
    return start_task(*nic, offer, std::move(given),
                      {.vp = first_vp,
                       .out_ring_bytes = ring_bytes / 2,
                       .slots = slots,
                       .mtu = mtu,
                       .reply_timeout = reply_timeout,
                       .drain_timeout = drain_timeout},
                      spread, token, out);
  }
  static vtr::task<void> start_task(hv::netvsc_lanes& nic, hv::channel_offer offer,
                                    hv::netvsc_memory given, hv::netvsc_config config,
                                    hv::netvsc_spread_config spread, vtr::io::cancel_token token,
                                    std::string& out) {
    try {
      const bool done = co_await nic.start(offer, std::move(given), config, spread, token);
      out = done ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }
  vtr::task<void> stopping(vtr::io::cancel_token token, std::string& out) {
    try {
      back = co_await nic->stop(token);
      out = "ok";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
  }

public:
  static hv::spread_key key() {
    hv::spread_key out;
    for (std::size_t i = 0; i < out.size(); ++i)
      out[i] = static_cast<std::byte>(i * 37 + 11);
    return out;
  }

private:
  std::span<const std::byte> receive_buffer_;
};

} // namespace model
