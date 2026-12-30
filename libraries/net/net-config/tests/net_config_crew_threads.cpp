// What the cores of a machine share (vtr/net_config/detail/crew.hpp), used by threads that do run
// at the same time, unlike those of net::testing::office_cores: the frames between them, the news,
// who sleeps and is woken, the ports. Under ThreadSanitizer it finds what no order of theirs shows.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <semaphore>
#include <span>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/net_config/detail/crew.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::detail::crew;
using net::detail::passed_frame;

namespace {

constexpr std::size_t cores = 4;
constexpr std::uint32_t rounds = 400; // bursts of each core

// The bells of the cores, as a board has them.
struct bells {
  std::array<std::counting_semaphore<>, cores> of{
      std::counting_semaphore<>(0), std::counting_semaphore<>(0), std::counting_semaphore<>(0),
      std::counting_semaphore<>(0)};
  static void ring(void* self, std::size_t core) noexcept {
    static_cast<bells*>(self)->of[core].release();
  }
  // False when nobody rang for a long time.
  bool wait(std::size_t core, auto most) { return of[core].try_acquire_for(most); }
};

// The beginning of each frame here; behind it each byte is one more than the last.
struct stamp {
  std::uint32_t from = 0, number = 0;
};
std::span<const std::byte> written(std::span<std::byte> room, stamp mark, std::size_t size) {
  std::memcpy(room.data(), &mark, sizeof mark);
  for (std::size_t i = sizeof mark; i < size; ++i)
    room[i] = std::byte(static_cast<std::uint8_t>(mark.number + i));
  return room.first(size);
}

// What one core saw; its thread's until that has ended.
struct seen {
  std::uint64_t sent = 0, refused = 0, came = 0;
  std::uint32_t slept = 0;
  std::uint32_t never_woken = 0; // something was there, and no bell rang
  std::uint32_t damaged = 0, out_of_order = 0, torn_news = 0;
};

struct machine {
  bells bell;
  crew all{cores, 4, {1, 2}, &bell, &bells::ring};
  std::atomic<std::size_t> busy{cores}; // cores that still send
  std::array<seen, cores> what;

  machine() { all.settle(cores, {}); }
  void run(std::size_t core);
};

// One core: sends its bursts, takes what comes, and sleeps when there is nothing.
class one_core {
public:
  one_core(machine& on, std::size_t core)
      : on_(&on), all_(&on.all), core_(core), saw_(&on.what[core]), dice_({core, 7}) {}

  void work() {
    all_->open(core_, true);
    if (core_ != 1) // that one stays with the ring that all share
      all_->widen(core_);
    std::uint32_t news = all_->news();
    for (std::uint32_t round = 0;;) {
      if (round < rounds) {
        burst(round);
        if (++round == rounds && on_->busy.fetch_sub(1, std::memory_order_acq_rel) == 1)
          all_->end_all();
      }
      const bool over = all_->ending() && round == rounds; // nobody sends any more
      bool any = take();
      if (const std::uint32_t now = all_->news(); now != news) {
        news = now;
        look_at_news();
        any = true;
      }
      if (any)
        continue;
      if (over)
        break;
      if (round < rounds && dice_.below(4) != 0)
        continue;
      if (all_->may_sleep(core_, news, true, core_ == 0)) {
        ++saw_->slept;
        if (round < rounds) // as with a timer: it goes on by itself
          (void)on_->bell.wait(core_, std::chrono::microseconds(200));
        else
          sleep(news);
        all_->awake(core_);
      }
    }
    if (core_ == 0) // as run_on_every_core waits
      while (all_->still_there()) {
        news = all_->news();
        if (all_->still_there() && all_->may_sleep(core_, news, true, true)) {
          sleep(news);
          all_->awake(core_);
        }
        (void)take();
      }
    else
      all_->left(core_);
  }

private:
  void burst(std::uint32_t round) {
    if (core_ == 0) {
      net::detail::network_news now;
      now.network = round + 1;
      now.route_count = round + 1;
      all_->tell(now);
    }
    std::array<std::byte, passed_frame::most> room;
    for (std::uint64_t i = dice_.below(24); i != 0; --i) {
      const std::size_t to = (core_ + 1 + dice_.below(cores - 1)) % cores;
      const std::size_t size = sizeof(stamp) + dice_.below(room.size() - sizeof(stamp) + 1);
      const auto frame = written(
          room, {static_cast<std::uint32_t>(core_), static_cast<std::uint32_t>(++number_)}, size);
      ++saw_->sent;
      if (to != 0 || dice_.below(2) == 0)
        saw_->refused += all_->pass(to, frame, 0, false, true) ? 0 : 1;
      else
        (void)all_->send(core_, frame, 0); // what is refused is counted as lost
    }
  }
  bool take() {
    const auto look = [&](std::array<std::uint32_t, cores>& last) {
      return [&](passed_frame&& it) noexcept {
        ++saw_->came;
        stamp mark;
        std::memcpy(&mark, it.bytes.data(), sizeof mark);
        std::array<std::byte, passed_frame::most> room;
        if (mark.from >= cores ||
            !std::ranges::equal(it.frame(), written(room, mark, it.frame().size()))) {
          ++saw_->damaged;
          return;
        }
        if (mark.number <= std::exchange(last[mark.from], mark.number))
          ++saw_->out_of_order;
      };
    };
    std::size_t any = all_->inbox(core_).drain(look(last_in_), 32);
    if (core_ == 0)
      for (int i = 0; i < 32 && all_->take_out(look(last_out_)); ++i)
        ++any;
    return any != 0;
  }
  void look_at_news() {
    const auto now = all_->told();
    if (now.route_count != now.network || now.network < network_)
      ++saw_->torn_news;
    network_ = now.network;
  }
  // The second wait is for one that was stopped between its writing and its ringing.
  void sleep(std::uint32_t news) {
    using std::chrono::seconds;
    const auto something = [&] {
      return all_->news() != news || !all_->inbox(core_).empty() ||
             (core_ == 0 && !all_->nothing_out());
    };
    while (!on_->bell.wait(core_, seconds(1)))
      if (something() && !on_->bell.wait(core_, seconds(5))) {
        ++saw_->never_woken;
        return;
      }
  }

  machine* on_;
  crew* all_;
  std::size_t core_;
  seen* saw_;
  random::generator dice_;
  std::uint32_t number_ = 0, network_ = 0;
  std::array<std::uint32_t, cores> last_in_{}, last_out_{};
};

void on_each_core(auto work) {
  std::vector<std::thread> threads;
  for (std::size_t core = 0; core < cores; ++core)
    threads.emplace_back([&work, core] { work(core); });
  for (std::thread& each : threads)
    each.join();
}

} // namespace

TEST_CASE("crew threads: each frame comes once and whole, or is counted, and no core sleeps on") {
  machine it;
  on_each_core([&](std::size_t core) { one_core(it, core).work(); });
  seen sum;
  for (const seen& each : it.what) {
    sum.sent += each.sent;
    sum.refused += each.refused;
    sum.came += each.came;
    CHECK_EQ(each.never_woken, 0u);
    CHECK_EQ(each.damaged, 0u);
    CHECK_EQ(each.out_of_order, 0u);
    CHECK_EQ(each.torn_news, 0u);
    sum.slept += each.slept;
  }
  CHECK(sum.slept > 0); // else nobody had to be woken
  CHECK(sum.came > sum.sent / 2);
  CHECK_EQ(sum.came + sum.refused + it.all.counts().lost, sum.sent);
}

TEST_CASE("crew threads: of the lost frames, those that were on their way out are told apart") {
  machine it;
  it.all.open(1, true);
  const std::array<std::byte, 60> frame{};
  std::size_t left = 0;
  while (it.all.send(1, frame, 0) && left < 10'000)
    ++left;
  CHECK_EQ(left, net::detail::crew_ring);
  for (std::size_t i = 0; i < net::detail::crew_ring + 2; ++i)
    CHECK(it.all.pass(1, frame, 0, false, true));
  CHECK_EQ(it.all.counts().lost, 3u);
  CHECK_EQ(it.all.counts().unsent, 1u);
}

namespace {

// One core of those between which one frame goes round. It has no timer, so the first wake that is
// lost stops all of them; it waits as a halt that ends at once does, to meet the others at each
// place of theirs.
struct passing_on {
  struct shared {
    std::array<std::atomic<bool>, cores> rung{};
    crew all{cores, 4, {1, 2}, this, [](void* self, std::size_t core) noexcept {
               static_cast<shared*>(self)->rung[core].store(true, std::memory_order_release);
             }};
    std::atomic<std::uint32_t> hops{0}, slept{0}, lost{0};
  };
  static constexpr std::uint32_t most_hops = 60'000;

  shared& on;
  std::size_t core;
  random::generator dice{{core, 11}};
  std::uint32_t news = 0;

  void work() {
    if (core > 1)
      on.all.widen(core);
    if (core == 1)
      pass_on();
    while (!on.all.ending()) {
      if (on.rung[core].load(std::memory_order_relaxed))
        (void)on.rung[core].exchange(false, std::memory_order_acquire);
      if (looked() || !on.all.may_sleep(core, news, true, core == 0))
        continue;
      on.slept.fetch_add(1, std::memory_order_relaxed);
      wait();
      on.all.awake(core);
    }
  }
  // Whether there was something.
  bool looked() {
    bool mine = false;
    const auto take = [&](passed_frame&&) noexcept { mine = true; };
    (void)on.all.inbox(core).drain(take, 64);
    if (core == 0)
      while (on.all.take_out(take)) {
      }
    if (mine) {
      for (std::uint64_t i = dice.below(64); i != 0; --i)
        std::atomic_signal_fence(std::memory_order_seq_cst);
      if (on.hops.fetch_add(1, std::memory_order_relaxed) >= most_hops)
        on.all.end_all();
      else
        pass_on();
    }
    return std::exchange(news, on.all.news()) != news || mine;
  }
  void pass_on() {
    const std::array<std::byte, 20> frame{};
    if (core != 0 && dice.below(2) == 0)
      (void)on.all.send(core, frame, 0);
    else
      (void)on.all.pass((core + 1 + dice.below(cores - 1)) % cores, frame, 0, false, true);
  }
  // Until it is rung. When the frame has not moved for five seconds, it or a wake was lost, and all
  // end.
  void wait() {
    using clock = std::chrono::steady_clock;
    auto from = clock::now();
    std::uint32_t then = on.hops.load(std::memory_order_relaxed);
    for (std::uint32_t i = 1; !on.rung[core].load(std::memory_order_acquire); ++i) {
      if (i % 1024 != 0)
        continue;
      std::this_thread::yield();
      if (clock::now() - from < std::chrono::seconds(5))
        continue;
      if (std::exchange(then, on.hops.load(std::memory_order_relaxed)) == then) {
        on.lost.fetch_add(1, std::memory_order_relaxed);
        on.all.end_all();
        return;
      }
      from = clock::now();
    }
  }
};

} // namespace

TEST_CASE("crew threads: one frame goes round cores that sleep until it comes") {
  passing_on::shared on;
  on.all.settle(cores, {});
  for (std::size_t core = 0; core < cores; ++core)
    on.all.open(core, true); // else the first frame may be refused
  on_each_core([&](std::size_t core) { passing_on{on, core}.work(); });
  CHECK_EQ(on.lost.load(), 0u);
  CHECK(on.hops > passing_on::most_hops);
  CHECK(on.slept > passing_on::most_hops / 10);
}

TEST_CASE("crew threads: a core that has a frame does not sleep, whenever that came") {
  machine it;
  it.all.open(1, true);
  const std::uint32_t news = it.all.news();
  CHECK(it.all.may_sleep(1, news, true, false));
  it.all.awake(1);
  const std::array<std::byte, 20> frame{};
  REQUIRE(it.all.pass(1, frame, 0, false, true)); // after its last look, while nobody rings
  CHECK(!it.all.may_sleep(1, news, true, false));
  (void)it.all.inbox(1).drain([](passed_frame&&) noexcept {}, 1);
  CHECK(it.all.may_sleep(1, news, true, false));
  it.all.awake(1);
}

namespace {

struct held {
  explicit held(std::size_t) {}
  std::atomic<std::uint32_t> uses{0};
};
const io::ipv6_endpoint door(io::ipv6_address::any(), 80);

} // namespace

TEST_CASE("crew threads: a port, what is held at it and a UDP port go from core to core") {
  machine it;
  int guarded_by_port = 0; // no atomic: whoever has the UDP port changes it
  std::atomic<std::uint32_t> taken{0};
  on_each_core([&](std::size_t core) {
    for (int i = 0; i < 500; ++i) {
      crew::port& at = it.all.listen(door, 0, 0);
      auto* const together = it.all.hold<held>(at);
      together->it.uses.fetch_add(1, std::memory_order_relaxed);
      if (!at.came())
        at.ended();
      it.all.leave(at);
      if (it.all.let_go(*together))
        delete together;
      if (it.all.take_udp(5353, core)) {
        ++guarded_by_port;
        taken.fetch_add(1, std::memory_order_relaxed);
        it.all.give_udp(5353);
      }
    }
  });
  CHECK(taken > 0);
  CHECK_EQ(static_cast<std::uint32_t>(guarded_by_port), taken.load());
}

TEST_CASE("crew threads: a UDP port is one core's alone or several cores', never both") {
  machine it;
  std::atomic<int> beside{0};
  std::atomic<std::uint32_t> alone{0}, together{0}, wrong{0};
  on_each_core([&](std::size_t core) {
    for (int i = 0; i < 2000; ++i) {
      if ((i + core) % 3 == 0) {
        if (!it.all.take_udp(443, core))
          continue;
        alone.fetch_add(1);
        wrong += beside.load() != 0 || it.all.udp_owner(443) != core ? 1 : 0;
        it.all.give_udp(443);
      } else if (it.all.take_udp_beside(443)) {
        beside.fetch_add(1);
        together.fetch_add(1);
        wrong += it.all.udp_owner(443) != crew::each_has_it ? 1 : 0;
        beside.fetch_sub(1);
        it.all.give_udp_beside(443);
      }
    }
  });
  CHECK_EQ(wrong.load(), 0u);
  CHECK(alone > 0);
  CHECK(together > 0);
  CHECK(!it.all.udp_owner(443)); // the last gave it back
  // As many as a machine has cores at most.
  for (std::size_t core = 0; core < net::detail::crew_most; ++core)
    CHECK(it.all.take_udp_beside(443));
  CHECK_EQ(it.all.udp_owner(443).value_or(0), crew::each_has_it);
}

TEST_CASE("crew threads: of several that fail at once one is the first, and all hear of the end") {
  for (int i = 0; i < 50; ++i) {
    machine it;
    std::atomic<int> first{0};
    std::array<std::optional<bool>, cores> has_why;
    on_each_core([&](std::size_t core) {
      try {
        raise<io_failure>(errc::timed_out);
      } catch (const failure&) {
        first += it.all.failed(failure_note::of_current()) ? 1 : 0;
      }
      has_why[core] = it.all.ending() && static_cast<bool>(it.all.failure());
    });
    CHECK_EQ(first.load(), 1);
    CHECK(std::ranges::all_of(has_why, [](const auto& each) { return each == true; }));
  }
}
