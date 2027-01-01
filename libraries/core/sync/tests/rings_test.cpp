// The cross-core rings and the wake flag: every interleaving of small scenarios under the
// model checker (sequential consistency, and TSO for the flag), then real threads at volume
// (run under TSan in the linux-tsan preset, which checks the memory orderings).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <semaphore>
#include <thread>
#include <vector>
#include <vtr/sync/rings.hpp>
#include <vtr/testing/model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace model = vtr::testing::model;

namespace {
constexpr std::uint64_t max_runs = 2'000'000;
// The wake flag's search (85150 schedules) takes over a minute under TSan, which adds only
// the fiber annotations' checks to a single-threaded model: there it runs its first 15000
// schedules, and every other preset runs all of them (2026-12-13).
#if defined(VTR_MODEL_TSAN)
constexpr std::uint64_t wake_flag_runs = 15'000;
#else
constexpr std::uint64_t wake_flag_runs = max_runs;
#endif
} // namespace

TEST_CASE("sync rings (model): spsc keeps order and loses nothing, in every interleaving") {
  model::scheduler s;
  bool violation = false;
  const auto runs = s.explore(
      [](model::scheduler& sch) {
        struct state {
          sync::spsc_ring<int, 2, model::atomics> ring;
          std::vector<int> got;
          int pushed = 0;
        };
        auto st = std::make_shared<state>();
        sch.spawn([st] { // three values into two cells, each tried once
          for (int v = 1; v <= 3; ++v)
            if (st->ring.try_push(v))
              ++st->pushed;
        });
        sch.spawn([st] { // two drains of at most one
          for (int i = 0; i < 2; ++i)
            st->ring.drain([&](int&& v) noexcept { st->got.push_back(v); }, 1);
        });
        return [st] {
          st->ring.drain([&](int&& v) noexcept { st->got.push_back(v); });
          if (static_cast<int>(st->got.size()) != st->pushed)
            return false; // lost or duplicated
          for (std::size_t i = 1; i < st->got.size(); ++i)
            if (st->got[i] <= st->got[i - 1])
              return false; // out of order
          return true;
        };
      },
      max_runs, &violation);
  std::printf("spsc: %llu interleavings\n", static_cast<unsigned long long>(runs));
  CHECK(!violation);
  CHECK(runs < max_runs); // explored to the end
}

TEST_CASE("sync rings (model): mpsc keeps each producer's order and loses nothing") {
  model::scheduler s;
  bool violation = false;
  const auto runs = s.explore(
      [](model::scheduler& sch) {
        struct state {
          sync::mpsc_ring<int, 2, model::atomics> ring;
          std::vector<int> got;
          int pushed = 0;
        };
        auto st = std::make_shared<state>();
        // Two producers race for two cells, three values: one finds it full unless the
        // consumer has freed a cell. Producer 0 sends two, so its order is checked.
        for (int p = 0; p < 2; ++p)
          sch.spawn([st, p] {
            for (int v = 1; v <= (p == 0 ? 2 : 1); ++v)
              if (st->ring.try_push(10 * p + v))
                ++st->pushed; // (model threads run one at a time)
          });
        sch.spawn([st] { st->ring.drain([&](int&& v) noexcept { st->got.push_back(v); }, 1); });
        return [st] {
          st->ring.drain([&](int&& v) noexcept { st->got.push_back(v); });
          bool ok = static_cast<int>(st->got.size()) == st->pushed;
          int last[3] = {0, 0, 0};
          for (int v : st->got) {
            ok &= v % 10 > last[v / 10]; // each producer's values in order
            last[v / 10] = v % 10;
          }
          if (!ok) {
            std::printf("  violation: pushed %d, got", st->pushed);
            for (int v : st->got)
              std::printf(" %d", v);
            std::printf("\n");
            std::fflush(stdout);
          }
          return ok;
        };
      },
      max_runs, &violation);
  std::printf("mpsc: %llu interleavings\n", static_cast<unsigned long long>(runs));
  CHECK(!violation);
  CHECK(runs < max_runs);
}

TEST_CASE("sync rings (model): the wake flag loses no wakeup and rings once per sleep") {
  model::scheduler s;
  bool violation = false;
  const auto runs = s.explore(
      [](model::scheduler& sch) {
        struct state {
          sync::mpsc_ring<int, 4, model::atomics> ring;
          sync::wake_flag<model::atomics> flag;
          int rings = 0, got = 0;
          bool slept = false;
        };
        auto st = std::make_shared<state>();
        for (int p = 0; p < 2; ++p)
          sch.spawn([st, p] {
            int v = p;
            (void)st->ring.try_push(v);
            if (st->flag.should_ring())
              ++st->rings;
          });
        sch.spawn([st] { // the consumer's loop, once: drain, or get ready to sleep and look again
          auto take = [&](int&&) noexcept { ++st->got; };
          if (st->ring.drain(take) == 0) {
            st->flag.prepare_sleep();
            if (st->ring.drain(take) == 0)
              st->slept = true; // it would block until its doorbell rings
            else
              st->flag.awake();
          }
        });
        return [st] {
          // Asleep with values waiting must mean a doorbell rang (exactly once for the sleep).
          if (st->slept && st->got == 0 && st->rings != 1)
            return false;
          return st->rings <= 1;
        };
      },
      wake_flag_runs, &violation);
  std::printf("wake flag: %llu interleavings\n", static_cast<unsigned long long>(runs));
  CHECK(!violation);
  if constexpr (wake_flag_runs == max_runs)
    CHECK(runs < max_runs); // explored to the end
  else
    CHECK(runs == wake_flag_runs); // the TSan prefix, all of it run
}

TEST_CASE("sync rings (model, TSO): the wake flag's fences keep a wakeup from being lost") {
  // Under sequential consistency (above) the fences change nothing. Under x86's store
  // order the consumer's "sleeping" store can wait in its store buffer while it looks at
  // the ring and finds it empty, and the producer then reads "awake" after publishing: both
  // fences forbid that, and removing either fails this test.
  model::scheduler s;
  bool violation = false;
  const auto runs = s.explore(
      [](model::scheduler& sch) {
        struct state {
          sync::spsc_ring<int, 4, model::tso_atomics> ring;
          sync::wake_flag<model::tso_atomics> flag;
          int rings = 0, got = 0;
          bool slept = false;
        };
        auto st = std::make_shared<state>();
        sch.spawn([st] {
          int v = 1;
          (void)st->ring.try_push(v);
          if (st->flag.should_ring())
            ++st->rings;
        });
        sch.spawn([st] {
          auto take = [&](int&&) noexcept { ++st->got; };
          if (st->ring.drain(take) == 0) {
            st->flag.prepare_sleep();
            if (st->ring.drain(take) == 0)
              st->slept = true;
            else
              st->flag.awake();
          }
        });
        return [st] {
          if (st->slept && st->got == 0 && st->rings != 1)
            return false; // asleep with a value waiting and no doorbell
          return st->rings <= 1;
        };
      },
      max_runs, &violation);
  std::printf("wake flag (TSO): %llu interleavings\n", static_cast<unsigned long long>(runs));
  CHECK(!violation);
  CHECK(runs < max_runs);
}

namespace {
// A semaphore of the model. One that is never released is found as a thread that waits for ever.
template <class A>
struct model_signal {
  typename A::template atomic<int> open;
  static inline bool too_many = false; // a release while another one was open
  explicit model_signal(int n) : open(n) {}
  void release() {
    if (open.exchange(1) != 0)
      too_many = true;
  }
  void acquire() {
    while (open.exchange(0) == 0)
      model::spin_pause();
  }
};

// A producer pushes `values`, rings after each, and closes or says no more: whether the
// consumer gets all of the values in every schedule, ends when it is told, and never two
// releases are open.
enum class at_the_end { closes, falls_silent };
template <class A>
std::uint64_t bell_schedules(int values, at_the_end last, bool* out_violation) {
  model::scheduler s;
  return s.explore(
      [=](model::scheduler& sch) {
        struct state {
          sync::mpsc_ring<int, 4, A> ring;
          sync::bell<model_signal<A>, A> bell;
          int got = 0;
          bool ended = false;
        };
        auto st = std::make_shared<state>();
        sch.spawn([=] {
          for (int v = 0; v < values; ++v) {
            (void)st->ring.try_push(int{v});
            st->bell.ring();
          }
          if (last == at_the_end::closes)
            st->bell.close();
        });
        sch.spawn([=] {
          while ((last == at_the_end::closes || st->got < values) && st->ring.wait(st->bell))
            st->ring.drain([&](int&&) noexcept { ++st->got; });
          st->ended = true;
        });
        return [=] { return st->ended && st->got == values && !model_signal<A>::too_many; };
      },
      wake_flag_runs, out_violation);
}
} // namespace

TEST_CASE("sync rings (model): a bell's consumer gets each value and ends when it is closed") {
  for (const int values : {0, 1, 2}) {
    bool violation = false;
    const auto runs = bell_schedules<model::atomics>(values, at_the_end::closes, &violation);
    std::printf("bell, %d values: %llu interleavings\n", values,
                static_cast<unsigned long long>(runs));
    CHECK(!violation);
    CHECK((runs < max_runs || wake_flag_runs != max_runs)); // explored to the end
  }
}

TEST_CASE("sync rings (model, TSO): a bell wakes its consumer with no later ring to help") {
  for (const auto last : {at_the_end::closes, at_the_end::falls_silent}) {
    bool violation = false;
    const auto runs = bell_schedules<model::tso_atomics>(1, last, &violation);
    std::printf("bell (TSO): %llu interleavings\n", static_cast<unsigned long long>(runs));
    CHECK(!violation);
    CHECK((runs < max_runs || wake_flag_runs != max_runs));
  }
}

// --- real threads --------------------------------------------------------------------------

namespace {
// Fails the test at a release while another one is open, which a std::binary_semaphore must
// never see.
struct one_open {
  std::binary_semaphore inner;
  std::atomic<int> open{0};
  explicit one_open(int n) : inner(n) {}
  void release() noexcept {
    if (open.fetch_add(1) != 0)
      too_many = true;
    inner.release();
  }
  void acquire() noexcept {
    inner.acquire(); // no producer releases again before the next prepare_sleep()
    open.fetch_sub(1);
  }
  static inline std::atomic<bool> too_many = false;
};
} // namespace
TEST_CASE("sync rings: a bell between threads, whose consumer sleeps and ends with every value") {
  constexpr std::uint32_t per = 20'000;
  constexpr int producers = 3;
  auto ring = std::make_unique<sync::mpsc_ring<std::uint32_t, 64>>();
  sync::bell<one_open> bell;
  std::atomic<int> running = producers;
  std::vector<std::thread> threads;
  for (int p = 0; p < producers; ++p)
    threads.emplace_back([&] {
      for (std::uint32_t v = 1; v <= per; ++v) {
        while (!ring->try_push(std::uint32_t{v})) {
          bell.ring();
          std::this_thread::yield();
        }
        bell.ring();
      }
      if (running.fetch_sub(1) == 1)
        bell.close();
    });
  std::uint64_t sum = 0;
  while (ring->wait(bell))
    ring->drain([&](std::uint32_t&& v) noexcept { sum += v; });
  for (std::thread& t : threads)
    t.join();
  CHECK_EQ(sum, std::uint64_t{producers} * per * (per + 1) / 2);
  CHECK(!one_open::too_many);
  CHECK(!ring->wait(bell)); // closed stays closed
}

TEST_CASE("sync rings: a million values from one thread to another, in order") {
  constexpr std::uint64_t total = 1'000'000;
  auto ring = std::make_unique<sync::spsc_ring<std::uint64_t, 1024>>();
  std::thread producer([&] {
    for (std::uint64_t v = 1; v <= total;) {
      if (ring->try_push(v))
        ++v;
      else
        std::this_thread::yield();
    }
  });
  std::uint64_t expect = 1;
  bool ordered = true;
  while (expect <= total) {
    if (ring->drain([&](std::uint64_t&& v) noexcept {
          ordered &= v == expect;
          ++expect;
        }) == 0)
      std::this_thread::yield();
  }
  producer.join();
  CHECK(ordered);
  CHECK(ring->empty());
}

TEST_CASE("sync rings: the wake flag loses no wakeup between two threads") {
  // The protocol with real threads and a real doorbell, on the host and (linux-aarch64)
  // under AArch64's weaker ordering. It does not prove the fences: on this x86 machine a
  // fence-less flag lost no wakeup in 2 million aligned rounds (the store-load window is
  // a few nanoseconds); the TSO model test above does, deterministically. The consumer
  // really sleeps on a doorbell, and the producer pauses at random so it sleeps often. A
  // lost wakeup is a sleep that ends by timeout with values waiting and no doorbell
  // coming (a second, longer wait rules out a producer merely descheduled after its push).
  constexpr std::uint32_t total = 50'000;
  auto ring = std::make_unique<sync::spsc_ring<std::uint32_t, 64>>();
  sync::wake_flag<> flag;
  std::counting_semaphore<1 << 30> bell(0);
  std::atomic<std::uint32_t> rings{0};
  std::thread producer([&] {
    std::uint64_t x = 0x9e3779b97f4a7c15ull;
    for (std::uint32_t v = 0; v < total;) {
      if (!ring->try_push(v)) {
        std::this_thread::yield();
        continue;
      }
      ++v;
      if (flag.should_ring()) {
        rings.fetch_add(1, std::memory_order_relaxed);
        bell.release();
      }
      x ^= x << 13, x ^= x >> 7, x ^= x << 17;
      for (std::uint64_t spin = x % 4096; spin; --spin) // lets the consumer fall asleep
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }
  });
  std::uint32_t expect = 0, sleeps = 0, prepared = 0, lost = 0;
  bool ordered = true;
  auto take = [&] {
    return ring->drain([&](std::uint32_t&& v) noexcept {
      ordered &= v == expect;
      ++expect;
    });
  };
  while (expect < total) {
    if (take())
      continue;
    flag.prepare_sleep();
    ++prepared;
    if (take()) { // the Dekker re-check: a value published before the flag was seen
      flag.awake();
      continue;
    }
    ++sleeps;
    if (!bell.try_acquire_for(std::chrono::milliseconds(100)) && !ring->empty() &&
        !bell.try_acquire_for(std::chrono::seconds(2)))
      ++lost; // values waiting, the flag up, and no doorbell
    flag.awake();
  }
  producer.join();
  CHECK(ordered);
  CHECK_EQ(lost, 0u);
  CHECK(sleeps > 100);             // the test did put the consumer to sleep
  CHECK(rings.load() <= prepared); // one doorbell per sleep at most
}

namespace {
template <sync::cell_layout L>
void four_producers(std::uint64_t per) {
  constexpr int producers = 4;
  auto ring = std::make_unique<sync::mpsc_ring<std::uint64_t, 256, sync::std_atomics, L>>();
  std::vector<std::thread> ps;
  for (int p = 0; p < producers; ++p)
    ps.emplace_back([&, p] {
      for (std::uint64_t i = 1; i <= per;) {
        const std::uint64_t v = (static_cast<std::uint64_t>(p) << 32) | i;
        // Half the producers write in place (try_push_with), half move a value in.
        const bool pushed =
            p % 2 ? ring->try_push_with([v](std::uint64_t& cell) noexcept { cell = v; })
                  : ring->try_push(std::uint64_t{v});
        if (pushed)
          ++i;
        else
          std::this_thread::yield();
      }
    });
  std::uint64_t last[producers] = {};
  std::uint64_t got = 0;
  bool ordered = true;
  while (got < per * producers) {
    if (ring->drain([&](std::uint64_t&& v) noexcept {
          const auto p = v >> 32, i = v & 0xffffffffu;
          ordered &= i == last[p] + 1;
          last[p] = i;
          ++got;
        }) == 0)
      std::this_thread::yield();
  }
  for (auto& t : ps)
    t.join();
  CHECK(ordered);
  CHECK(ring->empty());
}
} // namespace

TEST_CASE("sync rings: four producers into one consumer, each in order, none lost") {
  four_producers<sync::cell_layout::packed>(200'000);
}
TEST_CASE("sync rings: padded cells, four producers, each in order, none lost") {
  // Fewer: the layout changes no ordering, and qemu-user (linux-aarch64) is slow with threads.
  four_producers<sync::cell_layout::padded>(50'000);
}
TEST_CASE("sync rings: padded cells take a line each; packed ones keep their size") {
  using packed = sync::mpsc_ring<std::uint64_t, 256>;
  using padded = sync::mpsc_ring<std::uint64_t, 256, sync::std_atomics, sync::cell_layout::padded>;
  // 16-byte cells packed (sequence and value), 64 padded, plus the line-aligned tail and head.
  CHECK(sizeof(packed) <= 256 * 16 + 2 * sync::cache_line);
  CHECK(sizeof(padded) >= 256 * sync::cache_line);
  // A value wider than a line still fits its cell.
  struct wide {
    std::byte b[100];
  };
  using wide_ring = sync::mpsc_ring<wide, 4, sync::std_atomics, sync::cell_layout::padded>;
  CHECK(sizeof(wide_ring) >= 4 * 128);
}

TEST_CASE("sync rings: owned values move through and are destroyed with the ring") {
  static int live = 0;
  struct counted {
    int v = 0;
    explicit counted(int x) : v(x) { ++live; }
    counted(counted&& o) noexcept : v(o.v) { ++live; }
    ~counted() { --live; }
  };
  {
    sync::spsc_ring<counted, 4> s;
    sync::mpsc_ring<counted, 4> m;
    for (int i = 0; i < 3; ++i) {
      CHECK(s.try_push(counted(i)));
      CHECK(m.try_push(counted(i)));
    }
    CHECK_EQ(live, 6);
    s.drain([](counted&&) noexcept {}, 1);
    CHECK_EQ(live, 5);
  }
  CHECK_EQ(live, 0); // what was left went with the rings
  // Full rings refuse, and leave the value with the caller.
  sync::spsc_ring<int, 2> full;
  int v = 7;
  CHECK(full.try_push(v));
  CHECK(full.try_push(v));
  CHECK(!full.try_push(v));
  sync::mpsc_ring<int, 2> mfull;
  CHECK(mfull.try_push(1) && mfull.try_push(2) && !mfull.try_push(3));
}

TEST_CASE("sync rings: has_room says how many pushes find a place, at each fill and after a wrap") {
  sync::mpsc_ring<int, 4> ring;
  for (int round = 0; round < 7; ++round) { // each begins at another cell
    for (std::size_t in = 0; in <= 4; ++in) {
      for (std::size_t values = 1; values <= 9; ++values)
        CHECK_EQ(ring.has_room(values), in + values <= 4);
      CHECK_EQ(ring.try_push(1), in < 4);
    }
    (void)ring.drain([](int&&) noexcept {}, 3);
    CHECK(ring.has_room(3));
    CHECK(!ring.has_room(4));
    (void)ring.drain([](int&&) noexcept {});
    CHECK(ring.try_push(1));
    (void)ring.drain([](int&&) noexcept {});
  }
}

// Review P9D-13: a large value is written in its cell, only as much as the producer fills,
// with no temporary moved in.
TEST_CASE("sync rings: try_push_with fills a value in its cell; a full ring does not call it") {
  struct frame {
    std::uint16_t length = 0;
    std::byte bytes[1500];
  };
  sync::mpsc_ring<frame, 2> r;
  const frame* filled[3] = {};
  unsigned calls = 0;
  for (std::uint16_t n : {std::uint16_t{60}, std::uint16_t{1500}, std::uint16_t{7}})
    (void)r.try_push_with([&](frame& f) noexcept {
      filled[calls++] = &f;
      f.length = n;
      f.bytes[0] = std::byte{static_cast<unsigned char>(n)};
    });
  CHECK_EQ(calls, 2u); // the third found the ring full
  std::vector<std::uint16_t> got;
  std::vector<const frame*> where;
  r.drain([&](frame&& f) noexcept {
    got.push_back(f.length);
    where.push_back(&f);
    CHECK(f.bytes[0] == std::byte{static_cast<unsigned char>(f.length)});
  });
  REQUIRE(got.size() == 2u);
  CHECK_EQ(got[0], 60u);
  CHECK_EQ(got[1], 1500u);
  CHECK(where[0] == filled[0]); // the consumer sees the cell the producer wrote
  CHECK(where[1] == filled[1]);
}

// `has_room` is a hint when others push too: only their pushes may make it wrong.
TEST_CASE(
    "sync rings (model): with two producers a push after has_room said yes fails only when the "
    "other one pushed, and it says no only when the ring may be full") {
  model::scheduler s;
  bool violation = false;
  const auto runs = s.explore(
      [](model::scheduler& sch) {
        struct state {
          sync::mpsc_ring<int, 2, model::atomics> ring;
          int begun[2] = {0, 0}, ended[2] = {0, 0}; // each one's pushes
          bool right = true;
        };
        auto st = std::make_shared<state>();
        for (int p = 0; p < 2; ++p)
          sch.spawn([st, p] {
            for (int i = 0; i < 2 - p; ++i) {
              const int other = 1 - p, ended = st->ended[other];
              const bool room = st->ring.has_room(1);
              st->right &= room || st->begun[0] + st->begun[1] >= 2;
              ++st->begun[p];
              const bool pushed = st->ring.try_push(1);
              st->right &= pushed || !room || st->begun[other] > ended;
              ++st->ended[p];
            }
          });
        sch.spawn([st] { st->ring.drain([](int&&) noexcept {}, 1); });
        return [st] {
          st->ring.drain([](int&&) noexcept {});
          return st->right && st->ring.has_room(2) && !st->ring.has_room(3);
        };
      },
      max_runs, &violation);
  std::printf("has_room: %llu interleavings\n", static_cast<unsigned long long>(runs));
  CHECK(!violation);
  CHECK(runs < max_runs);
}
