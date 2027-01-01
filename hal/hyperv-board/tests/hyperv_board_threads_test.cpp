// Whole programs on every processor of a machine whose processors are threads that do run at the
// same time, each with a channel of the network adapter: joining, frames between the cores, an
// adapter that is replaced, the end and the next program. On linux-tsan a race is a failure, and
// on every preset a ring that is missing. hyperv_board_lanes_test.cpp has the same programs with
// one core at a time, in an order that a seed gives.
//
// The office, the host and core 0 are on the test's own thread. What another core says to the host
// waits for that thread. Rings and the clock are relaxed: they order nothing, so that
// ThreadSanitizer sees what the network and the driver leave out. The office's time goes on when
// all cores sleep.
#include "lanes_shop.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <thread>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/testing/hypervisor_model.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;

namespace {

constexpr std::size_t cores = 4;

class threads_board : public hv::testing::lanes_board {
  // A processor. Core 0's has a sleep alone.
  struct seat {
    threads_board* of;
    std::size_t number;
    std::atomic<bool> rung = false, asleep = false;
    std::atomic<std::int64_t> until = 0; // of its sleep
    std::atomic<net::core_part> part = nullptr;
    void* with = nullptr;
    hv::testing::hypervisor processor;
    std::vector<hv::page> pages{2};
    hv::basic_synic<hv::testing::access> interrupts{
        {.privileges = ~std::uint64_t{0}, .direct_timers = true}, pages[0], pages[1], {&processor}};
    hv::vmbus_interrupts channels{
        interrupts, [](void* self) noexcept { static_cast<seat*>(self)->ring(); }, this};
    std::thread thread;

    seat(threads_board& on, std::size_t core) : of(&on), number(core) {
      processor.on_interrupt = [this] { ring(); };
      interrupts.enable_source(hv::vmbus_source, 0x40);
      channels.asks_before_sleep();
    }
    void ring() noexcept { rung.store(true, std::memory_order_relaxed); }
    // Whether it has nothing to do before `time`.
    [[nodiscard]] bool rests(std::int64_t time) const noexcept {
      return part.load(std::memory_order_relaxed) == nullptr ||
             (asleep.load(std::memory_order_relaxed) && !rung.load(std::memory_order_relaxed) &&
              until.load(std::memory_order_relaxed) > time);
    }
  };

public:
  explicit threads_board(net::testing::office& at) : lanes_board(at) {
    for (std::size_t core = 0; core < ::cores; ++core)
      seats_.emplace_back(*this, core);
    for (std::size_t core = 1; core < ::cores; ++core)
      host.processors[static_cast<std::uint32_t>(core)] = &seats_[core].processor;
    host.take_call = [this](std::uint64_t control, std::uint64_t input) {
      return take_call(control, input);
    };
    publish();
  }
  ~threads_board() {
    over_.store(true, std::memory_order_relaxed);
    for (seat& each : seats_)
      if (each.thread.joinable())
        each.thread.join();
    host.take_call = {};
  }

  class core_type {
  public:
    core_type(threads_board& on, std::size_t core)
        : on_(&on), seat_(&on.seats_[core]), loop_(time::clock_ref(on.clock_)),
          chance_(1000 + core) {}
    [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
    [[nodiscard]] random::seeded_source& entropy() noexcept { return chance_; }
    [[nodiscard]] hv::netvsc_further& lane() noexcept { return on_->lanes().lane(seat_->number); }
    void join() noexcept {
      on_->lanes().join(seat_->number, loop_, seat_->channels,
                        static_cast<std::uint32_t>(seat_->number));
    }
    bool poll() noexcept {
      const bool any = seat_->channels.poll();
      return lane().poll() || any;
    }
    void wait(time::instant deadline) noexcept {
      if (!seat_->channels.before_sleep())
        return;
      const auto patience = std::chrono::steady_clock::now() + std::chrono::seconds(40);
      seat_->until.store(deadline.ns, std::memory_order_relaxed);
      seat_->asleep.store(true, std::memory_order_relaxed);
      while (!seat_->rung.load(std::memory_order_relaxed) && on_->clock_.now() < deadline) {
        if (std::chrono::steady_clock::now() > patience)
          panic("a core slept for 40 s, and nobody rang it");
        nap();
      }
      seat_->asleep.store(false, std::memory_order_relaxed);
      seat_->rung.store(false, std::memory_order_relaxed);
    }

  private:
    threads_board* on_;
    seat* seat_;
    exec::executor loop_;
    random::seeded_source chance_;
  };

  [[nodiscard]] static std::size_t cores() noexcept { return ::cores; }
  std::size_t start_cores(std::size_t most) noexcept {
    const std::size_t count = std::min(most, ::cores);
    for (std::size_t core = 1; core < count; ++core)
      if (!seats_[core].thread.joinable())
        seats_[core].thread = std::thread([this, &its = seats_[core]] { live(its); });
    return count;
  }
  void begin(std::size_t core, net::core_part part, void* with) noexcept {
    seats_[core].with = with;
    seats_[core].part.store(part, std::memory_order_release);
  }
  void rest() noexcept {
    for (const seat& each : seats_)
      while (each.part.load(std::memory_order_acquire) != nullptr)
        nap();
  }
  void ring(std::size_t core) noexcept { seats_[core].ring(); }

  bool poll() noexcept {
    bool any = false;
    for (std::size_t word = 0; word < signaled_.size(); ++word) {
      const std::uint64_t some = signaled_[word].exchange(0, std::memory_order_relaxed);
      any = any || some != 0;
      for (std::uint32_t bit = 0; bit < 64; ++bit)
        if ((some >> bit & 1) != 0)
          (void)host.call(signal_event, connections + word * 64 + bit, 0);
    }
    any = lanes_board::poll() || any;
    publish();
    return any;
  }
  void wait(time::instant deadline) noexcept {
    if (!vm().interrupts().before_sleep())
      return;
    std::int64_t until = deadline.ns;
    bool quiet = true;
    for (std::size_t core = 1; core < ::cores; ++core) {
      quiet = quiet && seats_[core].rests(clock_.now().ns);
      if (seats_[core].part.load(std::memory_order_relaxed) != nullptr)
        until = std::min(until, seats_[core].until.load(std::memory_order_relaxed));
    }
    if (seats_[0].rung.exchange(false, std::memory_order_relaxed)) // looked at last
      return;
    if (!quiet)
      return nap();
    lanes_board::wait(time::instant{until});
    publish();
  }

private:
  static constexpr std::uint32_t connections = 0x1000; // and the channel: vmbus_host's
  static constexpr std::uint64_t signal_event = 0x5d;
  // The office's time, as every core reads it.
  struct shared_clock {
    std::atomic<std::int64_t> time = 0;
    [[nodiscard]] time::instant now() const noexcept {
      return time::instant{time.load(std::memory_order_relaxed)};
    }
  };

  static void nap() noexcept { std::this_thread::sleep_for(std::chrono::microseconds(10)); }
  void publish() noexcept { clock_.time.store(vm().loop().now().ns, std::memory_order_relaxed); }
  bool take_call(std::uint64_t control, std::uint64_t input) noexcept {
    if (std::this_thread::get_id() == home_)
      return false;
    const std::uint64_t channel = (input & 0xffff'ffff) - connections;
    if ((control & 0xffff) != signal_event || channel >= 64 * signaled_.size())
      panic("a core but the first said something to the host");
    signaled_[channel / 64].fetch_or(std::uint64_t{1} << channel % 64, std::memory_order_relaxed);
    ring(0);
    return true;
  }
  void live(seat& its) noexcept {
    while (!over_.load(std::memory_order_relaxed)) {
      if (const net::core_part part = its.part.load(std::memory_order_acquire); part != nullptr) {
        its.asleep.store(false, std::memory_order_relaxed);
        part(its.with, its.number);
        its.part.store(nullptr, std::memory_order_release);
      }
      nap();
    }
  }

  std::thread::id home_ = std::this_thread::get_id();
  shared_clock clock_;
  std::array<std::atomic<std::uint64_t>, 4> signaled_{}; // by channel
  std::atomic<bool> over_ = false;
  std::deque<seat> seats_;
};
static_assert(net::many_core_board<threads_board>);

struct pc {
  net::testing::office office;
  threads_board board{office};
  net::stack& guest = office.add_machine(20);
  pc() {
    board.adapter().most_further = cores - 1;
    guest.configure({net::testing::addr(20), 24, {}});
  }
};

// Some guests at once, each with several visits that say into `out` who answered.
task<void> visits(pc& there, lanes::shop& to, std::string& out, int times) {
  for (int i = 0; i < times; ++i) {
    const char one =
        co_await lanes::visit(there.guest, lanes::address_of(to), static_cast<std::uint8_t>(i));
    out += one;
  }
}
task<void> a_crowd(pc& there, lanes::shop& to, std::string& out) {
  constexpr int guests = 5, times = 12;
  const std::size_t all = out.size() + guests * times;
  for (int i = 0; i < guests; ++i)
    there.office.loop.spawn(visits(there, to, out, times));
  while (out.size() < all)
    (void)co_await there.office.loop.sleep_for(100_ms);
}

} // namespace

TEST_CASE("board threads: every core serves on its channel, program after program") {
  for (int round = 0; round < 3; ++round) {
    pc at;
    for (int program = 0; program < 3; ++program) {
      lanes::shop it;
      std::string who;
      at.office.loop.spawn([](pc& there, lanes::shop& to, std::string& out) -> task<void> {
        (void)co_await there.office.loop.sleep_for(10_s);
        co_await a_crowd(there, to, out);
        to.closes = true;
      }(at, it, who));
      lanes::open_shop(at.board, it);
      CHECK_EQ(lanes::cores_of(who), lanes::all_of(cores));
      CHECK_EQ(it.ended.load(), static_cast<int>(cores));
      for (std::size_t core = 0; core < cores; ++core)
        CHECK(at.board.card().frames_of(core) > 40);
    }
  }
}

TEST_CASE("board threads: the adapter goes and comes while the cores join, serve and end") {
  // The first steps are within the start, the others while guests are there.
  for (int step = 0; step < 16; ++step) {
    pc at;
    lanes::shop it;
    std::string who;
    const time::duration when = step < 8 ? time::microseconds(step * step * 150)
                                         : 10_s + time::microseconds((step - 8) * 3'700);
    at.board.after(when, [&at] { at.board.take_adapter(); });
    at.board.after(when + 1_s, [&at] {
      at.board.add_adapter();
      at.board.adapter().most_further = cores - 1;
    });
    at.office.loop.spawn(
        [](pc& there, lanes::shop& to, bool early_end, std::string& out) -> task<void> {
          (void)co_await there.office.loop.sleep_for(10_s);
          std::string cut_off;
          co_await a_crowd(there, to, cut_off);
          (void)co_await there.office.loop.sleep_for(20_s);
          co_await a_crowd(there, to, out);
          if (early_end) // and it goes with the end
            there.board.take_adapter();
          to.closes = true;
        }(at, it, step % 2 == 0, who));
    lanes::open_shop(at.board, it);
    CHECK_EQ(lanes::cores_of(who), lanes::all_of(cores));
  }
}

TEST_CASE("board threads: what a core opens itself has its answers, on every core at once") {
  pc at;
  at.office.loop.spawn([](pc& there) -> task<void> {
    auto door = there.guest.tcp6_listen(lanes::door_port);
    while (auto one = co_await door.accept())
      there.office.loop.spawn(lanes::echo(std::move(*one), 'd'));
  }(at));
  std::atomic<int> answered = 0;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, std::atomic<int>& right) -> task<void> {
        (void)co_await net.loop().sleep_for(10_s);
        for (int i = 0; i < 20; ++i) {
          auto line = co_await net.connect(
              io::ipv6_endpoint(io::ipv4_endpoint(net::testing::addr(20), lanes::door_port)));
          if (!line)
            continue;
          std::vector<std::byte> room(2000);
          line->shutdown_write();
          const auto got = co_await line->read(lease::borrow(room));
          if (got.status && *got.status == 1 && room[0] == std::byte('d'))
            ++right;
        }
      },
      answered);
  CHECK_EQ(answered.load(), static_cast<int>(20 * cores));
}
