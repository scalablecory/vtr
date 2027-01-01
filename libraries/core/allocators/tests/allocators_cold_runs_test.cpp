// The page heap's warm and cold runs (chunk_heap.hpp, "Cold runs"): which free runs give their
// memory back and when, that nobody has one meanwhile, what a steady load pays (nothing), and a
// chunk whose runs are being cooled while its last one is freed. TSan runs the threaded case.
#include <vtr/allocators/chunk_heap.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <random>
#include <thread>
#include <vector>

using namespace vtr::alloc;

namespace {

constexpr std::size_t chunk = 256 * 1024; // 64 pages; runs of 16, 32, 64 and 128 KiB cool
constexpr std::size_t run = 16 * 1024;
constexpr std::byte lost{0xcd}; // what cool() leaves in a page

struct piece {
  std::byte* at;
  std::size_t bytes;
};

// The chunks live as long as this, so that one given back stays readable.
struct machine {
  ~machine() {
    for (void* p : all)
      ::operator delete(p, std::align_val_t{chunk});
  }
  std::mutex lists;
  std::vector<void*> all, back;
  std::vector<piece> cooled;
  void (*while_cooling)(piece) = nullptr;
};

struct source {
  machine* of = nullptr;
  void* take(std::size_t bytes, std::size_t align) noexcept {
    const std::scoped_lock lock(of->lists);
    if (bytes == chunk && !of->back.empty()) {
      void* const p = of->back.back();
      of->back.pop_back();
      return p;
    }
    void* const p = ::operator new(bytes, std::align_val_t{align});
    of->all.push_back(p);
    return p;
  }
  void give(void* p, std::size_t) noexcept {
    const std::scoped_lock lock(of->lists);
    of->back.push_back(p);
  }
  void cool(void* p, std::size_t bytes) noexcept {
    std::memset(p, static_cast<int>(lost), bytes);
    {
      const std::scoped_lock lock(of->lists);
      of->cooled.push_back({static_cast<std::byte*>(p), bytes});
    }
    if (of->while_cooling)
      of->while_cooling({static_cast<std::byte*>(p), bytes});
  }
};
static_assert(cooling_source<source>);

using heap_type = chunk_page_heap<concurrent, source, chunk>;
constexpr std::size_t warm = heap_type::warm_runs(2), batch = warm / 4;

std::vector<std::byte*> take(heap_type& h, std::size_t count, std::size_t bytes = run) {
  std::vector<std::byte*> out;
  for (std::size_t i = 0; i < count; ++i)
    out.push_back(static_cast<std::byte*>(h.allocate(bytes)));
  return out;
}

std::size_t bytes_of(const std::vector<piece>& pieces) {
  std::size_t sum = 0;
  for (const piece& p : pieces)
    sum += p.bytes;
  return sum;
}

bool inside(const std::byte* p, const std::vector<piece>& pieces) {
  return std::ranges::any_of(pieces, [&](piece c) { return p >= c.at && p < c.at + c.bytes; });
}

} // namespace

TEST_CASE("cold runs: how many of each size stay warm") {
  CHECK_EQ(heap_type::warm_runs(2), 64u); // 16 KiB
  using large = chunk_page_heap<concurrent, source, (2 << 20)>;
  CHECK_EQ(large::warm_runs(4), 64u); // 64 KiB, 4 MiB of them
  CHECK_EQ(large::warm_runs(5), 32u);
  CHECK_EQ(large::warm_runs(8), 4u); // 1 MiB, the largest from a chunk
  CHECK(!heap_type::cools(1));
  CHECK(heap_type::cools(2));
  CHECK(heap_type::cools(5));
  CHECK(!heap_type::cools(6)); // above half a chunk: it isn't the heap's to keep
}

// Every other run stays held, so that no chunk is wholly free.
TEST_CASE("cold runs: the free runs over the limit are cooled, those freed first") {
  machine m;
  heap_type h(source{&m});
  const auto runs = take(h, 2 * (warm + batch));
  std::vector<std::byte*> freed;
  for (std::size_t i = 0; i < runs.size(); i += 2)
    freed.push_back(runs[i]);
  for (std::size_t i = 0; i + 1 < freed.size(); ++i)
    h.deallocate(freed[i], run);
  CHECK(m.cooled.empty());
  h.deallocate(freed.back(), run);
  CHECK_EQ(m.cooled.size(), batch); // no two are neighbors
  CHECK_EQ(bytes_of(m.cooled), batch * run);
  bool first_ones = true;
  for (std::size_t i = 0; i < freed.size(); ++i)
    first_ones = first_ones && inside(freed[i], m.cooled) == (i < batch);
  CHECK(first_ones);

  // A warm one is taken first, the one freed last before all, then the cold ones.
  CHECK(h.allocate(run) == freed.back());
  bool warm_first = true;
  for (std::size_t i = 1; i < warm; ++i)
    warm_first = warm_first && !inside(static_cast<std::byte*>(h.allocate(run)), m.cooled);
  CHECK(warm_first);
  const std::size_t chunks = h.stats().chunks;
  bool then_cold = true;
  for (std::size_t i = 0; i < batch; ++i)
    then_cold = then_cold && inside(static_cast<std::byte*>(h.allocate(run)), m.cooled);
  CHECK(then_cold);
  CHECK_EQ(h.stats().chunks, chunks);
}

TEST_CASE("cold runs: neighbors are cooled in one call, whichever was freed first") {
  for (const bool upwards : {true, false}) {
    machine m;
    heap_type h(source{&m});
    auto runs = take(h, 2 * (warm + batch));
    // One held in each chunk, and the others freed in the order of their addresses.
    std::ranges::sort(runs);
    if (!upwards)
      std::ranges::reverse(runs);
    std::uintptr_t held_in = 0;
    std::size_t freed = 0;
    for (std::byte* p : runs) {
      const std::uintptr_t in = reinterpret_cast<std::uintptr_t>(p) / chunk;
      if (in == held_in && freed < warm + batch) {
        h.deallocate(p, run);
        ++freed;
      }
      held_in = in;
    }
    REQUIRE(freed == warm + batch);
    CHECK_EQ(bytes_of(m.cooled), batch * run);
    CHECK(m.cooled.size() <= 3); // a call for each chunk
  }
}

TEST_CASE("cold runs: a load that rises and falls by less than the limit cools nothing") {
  machine m;
  heap_type h(source{&m});
  const auto all = take(h, 2 * (warm + batch - 1)); // every second one stays: no chunk goes back
  for (std::size_t i = 0; i < all.size(); i += 2)
    h.deallocate(all[i], run);
  for (int i = 0; i < 100; ++i)
    for (std::byte* p : take(h, warm + batch - 1))
      h.deallocate(p, run);
  CHECK(m.cooled.empty());
  CHECK_EQ(h.stats().given_back, 0u);
}

TEST_CASE("cold runs: what nobody has used yet is cold") {
  machine m;
  heap_type h(source{&m});
  constexpr std::size_t quarter = chunk / 4, half = chunk / 2;
  void* const used = h.allocate(quarter);
  h.deallocate(used, quarter);
  REQUIRE(h.allocate(half)); // the end of the first chunk
  REQUIRE(h.allocate(half)); // that of the next, in front of which a quarter stays free
  CHECK_EQ(h.stats().chunks, 2u);
  CHECK(h.allocate(quarter) == used);
}

TEST_CASE("cold runs: smaller runs are never cooled") {
  machine m;
  heap_type h(source{&m});
  const auto runs = take(h, 2000, run / 2);
  for (std::size_t i = 0; i < runs.size(); i += 2)
    h.deallocate(runs[i], run / 2);
  CHECK(m.cooled.empty());
}

namespace {
heap_type* other_heap = nullptr;
bool took_one = false;
std::vector<void*> others;
} // namespace

TEST_CASE("cold runs: another core can't take a run that is being cooled") {
  machine m;
  heap_type h(source{&m});
  const auto runs = take(h, 2 * (warm + batch));
  other_heap = &h;
  took_one = false;
  others.clear();
  m.while_cooling = [](piece c) {
    if (!others.empty())
      return;
    for (std::size_t i = 0; i < 2 * warm; ++i) {
      others.push_back(other_heap->allocate(run));
      took_one = took_one || inside(static_cast<std::byte*>(others.back()), {c});
    }
  };
  for (std::size_t i = 0; i < runs.size(); i += 2)
    h.deallocate(runs[i], run);
  CHECK_EQ(others.size(), 2 * warm);
  CHECK(!took_one);
}

// While runs of a chunk are being cooled, another core frees the last one that is held in it. It
// doesn't find them, and leaves the chunk; who cools them gives it back.
TEST_CASE("cold runs: a chunk whose last run is freed while others of it are cooled goes back") {
  machine m;
  heap_type h(source{&m});
  auto spare = take(h, 15); // one chunk's
  auto first = take(h, 15); // the next one's
  auto rest = take(h, 200);
  for (std::byte* p : spare)
    h.deallocate(p, run);
  REQUIRE(h.stats().given_back == 0);
  static std::byte* last;
  last = first.back();
  first.pop_back();
  other_heap = &h;
  m.while_cooling = [](piece) {
    if (last)
      other_heap->deallocate(std::exchange(last, nullptr), run);
  };
  for (std::byte* p : first)
    h.deallocate(p, run);
  // Others until the first ones are cooled: every second one, so that each chunk keeps some.
  for (std::size_t i = 0; i < rest.size() && last; i += 2)
    h.deallocate(rest[i], run);
  CHECK(last == nullptr);
  CHECK(h.stats().given_back >= 1);
  const page_gauge g = h.gauge();
  CHECK_EQ(g.taken, g.held + g.free + h.stats().chunks);
}

namespace {

// Counts the compare-and-swaps.
struct counted {
  static constexpr bool is_concurrent = true;
  static inline std::size_t swaps = 0;
  template <class T>
  class atomic : public std::atomic<T> {
  public:
    using std::atomic<T>::atomic;
    bool compare_exchange_weak(T& expected, T desired, std::memory_order s,
                               std::memory_order f) noexcept {
      ++swaps;
      return std::atomic<T>::compare_exchange_weak(expected, desired, s, f);
    }
  };
};

} // namespace

// One client that comes and goes beside many quiet ones: its run is alone in a chunk each time.
TEST_CASE("cold runs: emptying the spare or the current chunk again walks no stack") {
  for (const bool current : {false, true}) {
    machine m;
    chunk_page_heap<counted, source, chunk> h(source{&m});
    std::vector<void*> a;
    for (int i = 0; i < 15; ++i) // the spare's
      a.push_back(h.allocate(run));
    void* const other = h.allocate(run); // in the next chunk, the current one
    for (void* p : a)
      h.deallocate(p, run);
    if (current)
      h.deallocate(other, run);
    counted::swaps = 0;
    for (int i = 0; i < 100; ++i)
      h.deallocate(h.allocate(run), run);
    CHECK_EQ(counted::swaps, 200u); // a pop and a push
    if (!current)
      h.deallocate(other, run);
  }
}

TEST_CASE("cold runs: a free looks at the other free runs only when it cools some") {
  machine memory;
  chunk_page_heap<counted, source, chunk> h(source{&memory});
  void* const held = h.allocate(run);
  void* const mine = h.allocate(run);
  const auto pairs = [&](void* p) { // (`held` keeps its chunk in use)
    counted::swaps = 0;
    for (int i = 0; i < 20; ++i) {
      h.deallocate(p, run);
      p = h.allocate(run);
    }
    CHECK_EQ(counted::swaps, 40u);
  };
  // Chunks that go back take their runs along.
  for (int round = 0; round < 4; ++round) {
    std::vector<void*> burst;
    for (int i = 0; i < 60; ++i)
      burst.push_back(h.allocate(run));
    for (void* p : burst)
      h.deallocate(p, run);
  }
  CHECK(h.stats().given_back >= 6); // 90 runs, more than stay warm
  CHECK(memory.cooled.empty());
  pairs(mine);
  // And so do those that were cooled. The free that cools takes the stack and puts back what stays;
  // beside a free chunk too, since those whose runs it cools are in use.
  std::vector<void*> many;
  for (std::size_t i = 0; i < 4 * warm; ++i)
    many.push_back(h.allocate(run));
  const auto in = [](void* p) { return reinterpret_cast<std::uintptr_t>(p) / chunk; };
  const std::uintptr_t newest = in(many.back()); // the current chunk
  std::ranges::sort(many);
  std::size_t whole = 0; // a chunk that has all its runs here
  while (in(many[whole]) != in(many.at(whole + 14)) || in(many[whole]) == newest)
    ++whole;
  std::ranges::rotate(many, many.begin() + static_cast<std::ptrdiff_t>(whole));
  std::size_t most = 0;
  for (std::size_t i = 0; i < 15 + 2 * (warm + batch / 2); i += i < 15 ? 1 : 2) {
    counted::swaps = 0;
    h.deallocate(many[i], run);
    most = std::max(most, counted::swaps);
  }
  CHECK(!memory.cooled.empty());
  CHECK_EQ(most, 1 + 2 + batch);
  pairs(mine);
  h.deallocate(held, run);
}

// Two clients by turns, each alone in a chunk of its own, neither the current one: whoever goes
// empties a chunk while the other's is in use, so that the spare changes at each turn.
TEST_CASE("cold runs: two clients that come and go by turns walk no stack") {
  machine m;
  chunk_page_heap<counted, source, chunk> h(source{&m});
  std::vector<void*> all;
  for (int i = 0; i < 31; ++i) // two chunks full, and one in the current chunk
    all.push_back(h.allocate(run));
  const auto chunk_at = [](void* p) { return reinterpret_cast<std::uintptr_t>(p) / chunk; };
  REQUIRE(chunk_at(all[14]) != chunk_at(all[15]));
  REQUIRE(chunk_at(all[29]) != chunk_at(all[30]));
  // Each client's is freed last but one, so that it is what an allocation finds first.
  for (const int i : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14})
    h.deallocate(all[static_cast<std::size_t>(i)], run);
  for (const int i : {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29})
    h.deallocate(all[static_cast<std::size_t>(i)], run);
  void *one = all[0], *two = all[15];
  const std::uint64_t chunks = h.stats().chunks;
  counted::swaps = 0;
  for (int i = 0; i < 100; ++i) {
    h.deallocate(one, run);
    one = h.allocate(run);
    h.deallocate(two, run);
    two = h.allocate(run);
  }
  CHECK_EQ(counted::swaps, 400u);
  CHECK_EQ(h.stats().chunks, chunks);
  // Both go: one chunk stays as the spare, the other goes back.
  h.deallocate(one, run);
  h.deallocate(two, run);
  CHECK_EQ(h.stats().chunks, chunks - 1);
  h.deallocate(all[30], run);
}

// Random loads against a list of what is held: what somebody has is never cooled, no run is given
// twice, and the heap's own count is right at the end of each.
TEST_CASE("cold runs: random loads keep what is held and lose no page") {
  std::size_t cooled = 0, given_back = 0;
  for (unsigned seed = 0; seed < 40; ++seed) {
    std::mt19937 rng(seed);
    machine memory;
    heap_type h(source{&memory});
    struct entry {
      std::size_t bytes;
      std::byte stamp;
    };
    std::map<std::byte*, entry> held;
    std::vector<std::byte*> order;
    bool intact = true, apart = true;
    std::size_t pages = 0;
    for (int step = 0; step < 6000; ++step) {
      const bool rising = (step / (400 + 100 * static_cast<int>(seed % 7))) % 2 == 0;
      if (order.empty() || rng() % 8 < (rising ? 6u : 2u)) {
        const std::size_t bytes = page_bytes << (rng() % 8 < 6 ? 2 : rng() % 6);
        auto* const p = static_cast<std::byte*>(h.allocate(bytes));
        const auto next = held.lower_bound(p);
        apart =
            apart && (next == held.end() || p + bytes <= next->first) &&
            (next == held.begin() || std::prev(next)->first + std::prev(next)->second.bytes <= p);
        const auto stamp = static_cast<std::byte>(rng() % 200);
        p[0] = p[bytes - 1] = stamp;
        held.emplace(p, entry{bytes, stamp});
        order.push_back(p);
        pages += bytes / page_bytes;
      } else {
        const std::size_t k = rng() % 8 != 0 ? rng() % order.size() : order.size() - 1;
        std::byte* const p = order[k];
        order.erase(order.begin() + static_cast<std::ptrdiff_t>(k));
        const entry e = held.at(p);
        intact = intact && p[0] == e.stamp && p[e.bytes - 1] == e.stamp;
        held.erase(p);
        h.deallocate(p, e.bytes);
        pages -= e.bytes / page_bytes;
      }
    }
    CHECK(intact);
    CHECK(apart);
    const page_gauge g = h.gauge();
    CHECK_EQ(g.held, pages);
    CHECK_EQ(g.taken, g.held + g.free + h.stats().chunks);
    for (std::byte* p : order)
      h.deallocate(p, held.at(p).bytes);
    CHECK(h.stats().chunks <= 2u); // the current one and a spare
    cooled += memory.cooled.size();
    given_back += h.stats().given_back;
  }
  CHECK(cooled > 400);
  CHECK(given_back > 400);
}

TEST_CASE("cold runs: four threads that free and take past the limit keep what they hold") {
  machine m;
  heap_type h(source{&m});
  std::atomic<bool> bad{false};
  std::vector<std::thread> threads;
  for (unsigned t = 0; t < 4; ++t)
    threads.emplace_back([&, t] {
      std::mt19937 rng(t);
      std::vector<std::byte*> mine;
      for (int round = 0; round < 60; ++round) {
        for (std::size_t i = 0; i < 2 * warm; ++i) {
          mine.push_back(static_cast<std::byte*>(h.allocate(run)));
          mine.back()[0] = mine.back()[run - 1] = static_cast<std::byte>(t + 1);
        }
        while (mine.size() > rng() % 8) {
          const std::size_t k = rng() % mine.size();
          std::byte* const p = std::exchange(mine[k], mine.back());
          mine.pop_back();
          if (p[0] != static_cast<std::byte>(t + 1) || p[run - 1] != static_cast<std::byte>(t + 1))
            bad = true;
          h.deallocate(p, run);
        }
      }
      for (std::byte* p : mine)
        h.deallocate(p, run);
    });
  for (auto& thread : threads)
    thread.join();
  CHECK(!bad);
  CHECK(!m.cooled.empty());
  const page_gauge g = h.gauge();
  CHECK_EQ(g.held, 0u);
  CHECK_EQ(g.taken, g.free + h.stats().chunks);
}
