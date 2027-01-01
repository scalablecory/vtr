// The network driver with several channels, with a real thread for each core, on real time. The
// thread that makes this is the first core, and the host too, but for against_host(); each other
// core has its own loop, executor, SynIC and frames. lanes_fixture.hpp plays the same cores on one
// thread, in an order that the test chooses.
// What the threads tell each other goes through the driver under test alone: a ring here is a
// relaxed flag, which orders nothing, so that ThreadSanitizer sees what the driver leaves out. A
// core sleeps until its ring or its next timer, so a ring that is missing is a core that sleeps
// for good, and that panics.
#pragma once

#include "vmbus_fixture.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/hyperv/netvsc_lanes.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>

namespace model {

// How a core sleeps, and its clock. The flag is relaxed on purpose (above), which a real interrupt
// is not: on a processor that reorders loads a core could wake, not see the packet that rang, and
// sleep again. x86-64 does not.
class bell {
public:
  [[nodiscard]] static vtr::time::instant now() noexcept {
    return vtr::time::instant{std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count()};
  }
  void ring() noexcept { rung_.store(true, std::memory_order_relaxed); }
  void wait(vtr::time::instant deadline) noexcept {
    const vtr::time::instant patience = now() + vtr::time::seconds(20);
    while (!rung_.exchange(false, std::memory_order_relaxed)) {
      const vtr::time::instant at = now();
      if (at >= deadline)
        return;
      if (at >= patience)
        vtr::panic("a core slept for 20 s, and nobody rang it");
      std::this_thread::sleep_for(std::chrono::microseconds(20));
    }
  }

private:
  std::atomic<bool> rung_ = false;
};

// One core's frames. Nothing in it is atomic: a frame released on another thread is a race.
class own_frames {
public:
  vtr::lease take() {
    check();
    if (free_.empty())
      free_.push_back(&blocks_.emplace_back(block_type{this, std::make_unique<hv::page>()}));
    block_type* const block = free_.back();
    free_.pop_back();
    ++out;
    return {block->memory->bytes, std::uint32_t{4096},
            [](void* context, std::byte*) noexcept {
              auto* const of = static_cast<block_type*>(context);
              of->owner->check();
              --of->owner->out;
              of->owner->free_.push_back(of);
            },
            block};
  }
  void lives_here() noexcept { home_ = std::this_thread::get_id(); }
  int out = 0;

private:
  struct block_type {
    own_frames* owner;
    std::unique_ptr<hv::page> memory;
  };
  void check() const noexcept {
    if (std::this_thread::get_id() != home_)
      vtr::panic("a frame on another core than its pool's");
  }
  std::deque<block_type> blocks_;
  std::vector<block_type*> free_;
  std::thread::id home_ = std::this_thread::get_id();
};

// What a core does with its lane: it sends each frame back that is for it, and frames of its own
// when it is asked to.
struct echo_app {
  std::uint32_t number;
  own_frames frames = {};
  std::atomic<std::uint32_t> sends = 0;  // how many frames of its own it is still to send
  std::atomic<std::uint32_t> misled = 0; // frames that came to the wrong core
  std::atomic<std::uint32_t> unsent = 0; // refused, or the lane ended

  template <class Device>
  bool serve(Device& device) noexcept {
    if (!device.running())
      return false;
    bool progress = false;
    for (;;) {
      vtr::lease buffer = frames.take();
      auto done = device.try_receive(buffer);
      if (!done)
        break;
      progress = true;
      if (done->buffer.bytes().size() < 60 || done->buffer.bytes()[14] != std::byte(number))
        misled.fetch_add(1, std::memory_order_relaxed);
      send(device, std::move(done->buffer));
    }
    for (std::uint32_t left = sends.exchange(0, std::memory_order_relaxed); left != 0; --left) {
      vtr::lease frame = frames.take();
      std::ranges::fill(frame.append(100), std::byte(number));
      send(device, std::move(frame));
      progress = true;
    }
    return progress;
  }

private:
  template <class Device>
  void send(Device& device, vtr::lease frame) noexcept {
    bool sent = false;
    try {
      sent = device.try_transmit(std::move(frame)).has_value();
    } catch (const vtr::failure&) { // the lane ended
    }
    if (!sent)
      unsent.fetch_add(1, std::memory_order_relaxed);
  }
};

struct threads_fixture : bus_fixture<24, 40> {
  static constexpr std::size_t further_cores = 3;
  static constexpr hv::netvsc_slots slots{8, 24, 25};
  static constexpr std::size_t ring_bytes = 8 * std::size_t{4096};
  static constexpr std::uint32_t first_vp = 3; // core k's is k more

  // Core k, for k from 1: its loop's blocking source, too.
  struct core_type {
    core_type(threads_fixture& of, std::uint32_t k) : world(&of), number(k), app{k} {
      synic.enable_source(hv::vmbus_source, 0x40);
      hyper.on_interrupt = [this] { sleep.ring(); };
      interrupts.asks_before_sleep();
    }
    core_type(const core_type&) = delete;
    core_type& operator=(const core_type&) = delete;

    [[nodiscard]] vtr::time::instant now() const noexcept { return bell::now(); }
    void wait(vtr::time::instant deadline) noexcept {
      if (interrupts.before_sleep())
        sleep.wait(deadline);
    }
    // It computes for a while before it looks at a lane that was given, is asked for, or has
    // frames of its own to release.
    bool poll() noexcept {
      const hv::lane_state seen = lane().state();
      if (seen == hv::lane_state::open)
        compute(takes_after);
      if (seen == hv::lane_state::ending)
        compute(leaves_after);
      if (seen == hv::lane_state::returned)
        compute(releases_after);
      return false;
    }
    hv::netvsc_further& lane() const noexcept { return world->further[number - 1]; }

    threads_fixture* world;
    std::uint32_t number;
    bell sleep;
    hypervisor hyper;
    std::unique_ptr<std::array<hv::page, 2>> own_pages =
        std::make_unique<std::array<hv::page, 2>>();
    hv::basic_synic<access> synic{every_feature, (*own_pages)[0], (*own_pages)[1], access{&hyper}};
    hv::vmbus_interrupts interrupts{synic, &ring, this};
    vtr::exec::executor ex{vtr::time::clock_ref(*this)};
    echo_app app;
    // In microseconds.
    std::atomic<std::uint32_t> joins_after = 0, takes_after = 0, leaves_after = 0,
                               releases_after = 0;
    std::atomic<std::uint32_t> taken = 0; // lanes that it attached
    std::atomic<bool> leaves = false;
    std::thread thread;

    static void ring(void* context) noexcept { static_cast<core_type*>(context)->sleep.ring(); }
    static void compute(const std::atomic<std::uint32_t>& time) noexcept {
      if (const std::uint32_t us = time.load(std::memory_order_relaxed); us != 0)
        std::this_thread::sleep_for(std::chrono::microseconds(us));
    }
    void live() noexcept {
      app.frames.lives_here();
      compute(joins_after);
      lane().join({&ex, &interrupts, first_vp + number, {&ring, this}});
      work_type work{this};
      vtr::exec::event_loop(
          ex, [this] { return leaves.load(std::memory_order_acquire); }, *this, interrupts, work);
    }
    struct work_type {
      core_type* core;
      bool poll() noexcept {
        const hv::lane_state before = core->lane().state();
        const bool moved = core->lane().poll();
        if (before == hv::lane_state::open && core->lane().state() == hv::lane_state::attached)
          core->taken.fetch_add(1, std::memory_order_relaxed);
        return core->app.serve(core->lane()) || moved;
      }
    };
  };

  // The first core's blocking source, and the hypervisor's calls for every core. The host is on
  // this core's thread, so the signals of the others wait here for it.
  struct first_type {
    threads_fixture* world;
    bell sleep = {};
    std::atomic<std::uint64_t> signaled = 0; // by channel
    std::thread::id home = std::this_thread::get_id();
    std::atomic<bool> host_apart = false; // it has a thread of its own (against_host)

    static constexpr std::uint32_t connections = 0x1000; // and the channel: vmbus_host's
    static constexpr std::uint64_t signal_event = 0x5d;

    std::uint64_t call(std::uint64_t control, std::uint64_t input, std::uint64_t output) noexcept {
      const bool apart = host_apart.load(std::memory_order_relaxed);
      if (!apart && std::this_thread::get_id() == home)
        return world->host.call(control, input, output);
      const std::uint64_t channel = (input & 0xffff'ffff) - connections;
      if ((control & 0xffff) != signal_event || channel >= 64)
        vtr::panic("a core but the first said something to the host");
      signaled.fetch_or(std::uint64_t{1} << channel, std::memory_order_relaxed);
      if (!apart)
        sleep.ring();
      return 0;
    }
    // On the host's thread: what the cores told it.
    bool hear() {
      const std::uint64_t some = signaled.exchange(0, std::memory_order_relaxed);
      for (std::uint32_t channel = 0; channel < 64; ++channel)
        if ((some >> channel & 1) != 0)
          (void)world->host.call(signal_event, connections + channel, 0);
      return some != 0;
    }
    // Real time, but for the waits that were skipped.
    [[nodiscard]] vtr::time::instant now() const noexcept { return bell::now() + skipped; }
    bool poll() {
      world->loop.follow(now());
      const bool heard = hear();
      return world->loop.poll() || heard;
    }
    void wait(vtr::time::instant deadline) noexcept {
      if (!world->interrupts.before_sleep())
        return;
      const vtr::time::instant until = std::min(deadline, world->loop.next_event());
      const vtr::time::instant before = now();
      if (skips && until > before && until != vtr::time::instant::max() && world->no_core_has_one())
        skipped = skipped + (until - before);
      else
        sleep.wait(until == vtr::time::instant::max() ? until : until - skipped);
      world->loop.follow(now());
    }
    // Set while the test waits for time alone, once the cores have no lane any more.
    bool skips = false;
    vtr::time::duration skipped{0};
  };
  struct adapter_type {
    threads_fixture* world;
    bool poll() noexcept {
      if (!world->nic)
        return false;
      const bool moved = world->nic->poll();
      return world->app.serve(*world->nic) || moved;
    }
  };

  netvsp port{host};
  first_type first{this};
  std::array<hv::netvsc_further, further_cores> further =
      made(std::make_index_sequence<further_cores>());
  std::deque<core_type> cores;
  std::optional<hv::netvsc_lanes> nic;
  adapter_type adapter{this};
  echo_app app{0};
  hv::netvsc_memory back; // what the last stop() returned
  hv::channel_offer offer;
  // Longer than a core may sleep, so that no step ends by its time in place of a ring.
  vtr::time::duration drain_timeout = vtr::time::seconds(60);

  threads_fixture() {
    bus.emplace(ex, first, synic, offers, gpadls);
    interrupts.asks_before_sleep();
    host.add(port.device);
    hyper.on_interrupt = [this] { first.sleep.ring(); };
    for (std::uint32_t k = 1; k <= further_cores; ++k) {
      core_type& core = cores.emplace_back(*this, k);
      host.processors[first_vp + k] = &core.hyper;
    }
    nic.emplace(ex, *bus, interrupts, further);
    offer = offered(hv::network_class);
  }
  // The test stopped the adapter, if it ran.
  ~threads_fixture() {
    for (core_type& core : cores) {
      core.leaves.store(true, std::memory_order_release);
      core.sleep.ring();
      if (core.thread.joinable())
        core.thread.join();
      CHECK_EQ(core.app.frames.out, 0);
      CHECK_EQ(core.app.misled.load(), 0u);
    }
    CHECK_EQ(app.frames.out, 0);
    nic.reset();
    back = {};
    if (bus->connected())
      CHECK_EQ(disconnect(), std::string("ok"));
    bus.reset(); // before `first`, which it calls
    CHECK_EQ(memory.out, 0);
  }

  // The threads begin. Their pauses are set before.
  void begin_cores() {
    for (core_type& core : cores)
      core.thread = std::thread(&core_type::live, &core);
  }
  void play(vtr::task<void> script) {
    loop.follow(first.now()); // the bus was reached in virtual time
    vtr::exec::run(ex, std::move(script), first, *bus, interrupts, adapter);
  }
  // The host has a thread of its own, and sends the first core `times` frames, each after the
  // answer to the last. That core has no timer, so nothing but the host's interrupt ends its
  // sleep: one that is missing is a sleep of 20 s, which panics. Between two calls of play().
  struct crossings {
    std::uint64_t asleep = 0, turned_back = 0;
  };
  crossings against_host(std::uint32_t times) {
    std::atomic<bool> over = false;
    first.host_apart = true;
    std::thread outside([&] {
      port.spread.only = 0;
      const std::size_t before = port.sent_on.size();
      for (std::uint32_t i = 0; i < times; ++i) {
        for (std::uint32_t wait = i * 7 % 97; wait != 0; --wait)
          __asm__ volatile("" ::: "memory");
        port.arrive(frame_bytes(60));
        const vtr::time::instant patience = bell::now() + vtr::time::seconds(20);
        while (port.sent_on.size() < before + i + 1) {
          (void)first.hear();
          std::this_thread::yield();
          if (bell::now() >= patience)
            vtr::panic("the first core did not answer the host for 20 s");
        }
      }
      port.spread.only.reset();
      over.store(true, std::memory_order_relaxed);
      first.sleep.ring();
    });
    crossings met;
    // Its work before each sleep: longer after a sleep, shorter after a packet that came before
    // one, so that it stays near where the two cross.
    std::uint64_t work = 0;
    while (!over.load(std::memory_order_relaxed)) {
      bool any = interrupts.poll();
      any |= nic->poll();
      any |= app.serve(*nic);
      if (any)
        continue;
      for (std::uint64_t left = work; left != 0; --left)
        __asm__ volatile("" ::: "memory");
      if (!interrupts.before_sleep()) {
        ++met.turned_back;
        work -= work / 8;
        continue;
      }
      ++met.asleep;
      work = std::min<std::uint64_t>(work + work / 8 + 1, 1 << 20);
      first.sleep.wait(vtr::time::instant::max());
    }
    outside.join();
    first.host_apart = false;
    return met;
  }
  [[nodiscard]] bool no_core_has_one() const noexcept {
    return std::ranges::all_of(further, [](const hv::netvsc_further& lane) {
      return lane.state() == hv::lane_state::none || lane.state() == hv::lane_state::detached;
    });
  }

  // --- for a script, on the first core ---------------------------------------------------

  vtr::task<std::string> start() {
    hv::netvsc_memory given{memory.take(8), memory.take(32),
                            memory.take(pages_of(hv::netvsc_lanes::work_bytes(slots))),
                            memory.take(pages_of(slots.record_bytes()))};
    const hv::netvsc_config config{.vp = first_vp,
                                   .out_ring_bytes = ring_bytes / 2,
                                   .slots = slots,
                                   .drain_timeout = drain_timeout};
    const hv::netvsc_spread_config spread{.key = {},
                                          .slots = slots,
                                          .ring_bytes = ring_bytes,
                                          .out_ring_bytes = ring_bytes / 2,
                                          .pages = &pages_for_lane,
                                          .context = this};
    std::string out;
    try {
      const bool done = co_await nic->start(offer, std::move(given), config, spread);
      out = done ? "ok" : "canceled";
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
    co_return out;
  }
  vtr::task<std::string> stop() {
    std::string out = "ok";
    try {
      back = co_await nic->stop();
    } catch (const vtr::failure& failure) {
      out = failure.what();
    }
    co_return out;
  }
  // stop() beside the script, which sees its end in `out`.
  vtr::task<void> stop_into(std::string& out) {
    std::string how = co_await stop();
    out = std::move(how);
  }
  void begin_stop(std::string& out) { vtr::start_detached(stop_into(out)); }

  vtr::task<void> pause(std::uint32_t us) {
    (void)co_await ex.sleep_for(vtr::time::microseconds(us));
  }
  // For 20 s at most, then it panics.
  template <class Condition>
  vtr::task<void> until(Condition condition) {
    const vtr::time::instant patience = ex.now() + vtr::time::seconds(20);
    while (!condition()) {
      if (ex.now() >= patience)
        vtr::panic("a condition that did not come in 20 s");
      co_await pause(30);
    }
  }
  // Frames for each core, on its channel, which each sends back on it: `times` times three.
  vtr::task<void> echoes(std::uint32_t times) {
    for (std::uint32_t round = 0; round < times; ++round) {
      const std::size_t before = port.sent_on.size();
      for (std::uint32_t core = 0; core <= further_cores; ++core)
        for (std::uint32_t i = 0; i < 3; ++i) {
          frame_bytes frame(60 + i);
          frame[14] = std::byte(core);
          port.spread.only = core;
          port.arrive(std::move(frame));
        }
      port.spread.only.reset();
      co_await until([&] { return port.sent_on.size() >= before + 3 * (further_cores + 1); });
      for (std::uint32_t core = 0; core <= further_cores; ++core)
        CHECK_EQ(std::count(port.sent_on.begin() + static_cast<std::ptrdiff_t>(before),
                            port.sent_on.end(), core),
                 3);
    }
  }

private:
  static constexpr std::size_t pages_of(std::size_t bytes) { return (bytes + 4095) / 4096; }
  template <std::size_t... I>
  std::array<hv::netvsc_further, further_cores> made(std::index_sequence<I...>) {
    return {((void)I, hv::netvsc_further(ex, hv::core_ring{&ring_first, &first.sleep}))...};
  }
  static void ring_first(void* context) noexcept { static_cast<bell*>(context)->ring(); }
  static vtr::lease pages_for_lane(void* context, std::size_t bytes) noexcept {
    return static_cast<threads_fixture*>(context)->memory.take(bytes / 4096);
  }
};

} // namespace model
