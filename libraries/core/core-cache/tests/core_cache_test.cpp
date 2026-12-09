// Per-core caches: local allocation and reuse, the limits, remote frees in batches through
// the owner's ring (a full ring deferring, never losing), and four threads exchanging blocks
// (run under TSan in the linux-tsan preset).
#include <algorithm>
#include <atomic>
#include <memory>
#include <random>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/core-cache/core_cache.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
template <std::size_t Bytes>
struct region {
  alignas(64) std::byte b[Bytes];
  std::span<std::byte> span() { return b; }
};
} // namespace

TEST_CASE("core-cache: each core's cache has a cache line of its own") {
  auto r = std::make_unique<region<1 << 16>>();
  auto h = std::make_unique<core_cache::core_heaps<4>>(r->span());
  for (std::size_t i = 0; i < 4; ++i)
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(&h->on(i)) % sync::cache_line, 0u);
  CHECK(sizeof(core_cache::core_heaps<4>::cache) % sync::cache_line == 0);
}

TEST_CASE("core-cache: blocks come in size classes, aligned, and a freed one is reused") {
  auto r = std::make_unique<region<1 << 16>>();
  core_cache::core_heaps<1> h(r->span());
  auto& c = h.on(0);
  void* a = c.allocate(1);
  void* b = c.allocate(16);
  void* d = c.allocate(17); // the 32-byte class
  REQUIRE(a && b && d);
  for (void* p : {a, b, d})
    CHECK(reinterpret_cast<std::uintptr_t>(p) % 16 == 0);
  CHECK_EQ(c.stats().live_bytes, 16u + 16u + 32u);
  c.deallocate(b);
  CHECK(c.allocate(10) == b); // the same class, last freed first
  c.deallocate(d);
  CHECK(c.allocate(16) != d); // another class: not reused for it
  CHECK(c.allocate(4096) != nullptr);
  CHECK(c.allocate(4097) == nullptr);
  CHECK(c.allocate(8, 32) == nullptr); // alignment over 16 is not offered
  CHECK_EQ(c.stats().refused, 2u);
}

TEST_CASE("core-cache: a core's span runs out; its frees make room again") {
  auto r = std::make_unique<region<4 * (16 + 1024)>>();
  core_cache::core_heaps<1> h(r->span());
  auto& c = h.on(0);
  std::vector<void*> got;
  for (void* p = c.allocate(1024); p; p = c.allocate(1024))
    got.push_back(p);
  CHECK_EQ(got.size(), 4u);
  CHECK_EQ(c.stats().refused, 1u);
  c.deallocate(got.back());
  CHECK(c.allocate(1000) == got.back());
}

TEST_CASE("core-cache: a double free, or a pointer from outside, panics") {
  for (int which = 0; which < 3; ++which) {
    const pid_t pid = ::fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
      auto r = std::make_unique<region<1 << 12>>();
      core_cache::core_heaps<2> h(r->span());
      void* p = h.on(0).allocate(32);
      if (which == 0) {
        h.on(0).deallocate(p);
        h.on(0).deallocate(p); // twice
      } else if (which == 2) {
        h.on(1).deallocate(p);
        h.on(1).deallocate(p); // twice by another core: caught before it is batched again
      } else {
        static std::byte outside[64];
        h.on(0).deallocate(outside + 16);
      }
      vtr::testing::exit_child(0);
    }
    int status = 0;
    REQUIRE(::waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
  }
}

TEST_CASE("core-cache: another core's blocks go back in batches and are reused by their owner") {
  auto r = std::make_unique<region<1 << 16>>();
  core_cache::core_heaps<2, 4> h(r->span());
  auto& a = h.on(0);
  auto& b = h.on(1);
  std::vector<void*> blocks;
  for (int i = 0; i < 6; ++i)
    blocks.push_back(a.allocate(64));
  for (void* p : blocks)
    b.deallocate(p); // core 1 frees core 0's: a batch of 4 goes at once, 2 wait
  CHECK_EQ(b.stats().remote_frees, 6u);
  CHECK_EQ(b.stats().batches_sent, 1u);
  CHECK_EQ(a.collect(), 4u);
  CHECK(b.flush());
  CHECK_EQ(a.collect(), 2u);
  CHECK_EQ(a.stats().live_bytes, 0u);
  // Reused by core 0.
  void* again = a.allocate(64);
  CHECK(std::find(blocks.begin(), blocks.end(), again) != blocks.end());
  CHECK_EQ(h.owner_of(again), 0u);
}

TEST_CASE("core-cache: with the owner's ring full a batch waits with its sender, not lost") {
  auto r = std::make_unique<region<1 << 16>>();
  core_cache::core_heaps<2, 1, 2> h(r->span()); // batches of one, rings of two
  auto& a = h.on(0);
  auto& b = h.on(1);
  void* p[3] = {a.allocate(16), a.allocate(16), a.allocate(16)};
  b.deallocate(p[0]);
  b.deallocate(p[1]);
  b.deallocate(p[2]); // the ring is full: kept
  CHECK_EQ(b.stats().batches_sent, 2u);
  CHECK_EQ(b.stats().batches_deferred, 1u);
  CHECK(!b.flush()); // still full
  CHECK_EQ(a.collect(), 2u);
  CHECK(b.flush());
  CHECK_EQ(a.collect(), 1u);
  CHECK_EQ(a.stats().live_bytes, 0u);
}

TEST_CASE("core-cache: frees past a deferred full batch grow it; teardown rounds return all") {
  // Phase 7 review: the batch was an array of Batch pointers, and a free past a full
  // deferred one wrote beyond it (into its count).
  auto r = std::make_unique<region<1 << 16>>();
  core_cache::core_heaps<2, 2, 2> h(r->span()); // batches of two, rings of two
  auto& a = h.on(0);
  auto& b = h.on(1);
  std::vector<void*> blocks;
  for (int i = 0; i < 12; ++i)
    blocks.push_back(a.allocate(16));
  for (void* p : blocks)
    b.deallocate(p); // two batches fill the ring; the other 8 wait in one growing batch
  CHECK_EQ(b.stats().batches_sent, 2u);
  // One flush and one collect, as the old teardown text had it, leave blocks behind.
  (void)b.flush();
  CHECK_EQ(a.collect(), 4u);
  CHECK(a.stats().live_bytes != 0u);
  // The documented teardown: rounds of flush and collect until all flushes succeed and a
  // round collects nothing.
  for (int round = 0; round < 8; ++round) {
    const bool fa = a.flush();
    const bool fb = b.flush();
    const bool flushed = fa && fb;
    const std::size_t got = a.collect() + b.collect();
    if (flushed && got == 0)
      break;
  }
  CHECK_EQ(a.stats().live_bytes, 0u);
  CHECK_EQ(a.stats().collected, 12u);
}

TEST_CASE("core-cache: four threads allocate, pass blocks around and free them; all come back") {
  constexpr std::size_t cores = 4;
  constexpr int rounds = 20'000;
  auto r = std::make_unique<region<4 << 20>>();
  core_cache::core_heaps<cores, 16, 64> h(r->span());
  // A mailbox per (sender, receiver) pair carrying blocks to free.
  using box = sync::spsc_ring<void*, 256>;
  std::vector<std::unique_ptr<box>> boxes(cores * cores);
  for (auto& b : boxes)
    b = std::make_unique<box>();
  std::atomic<int> working{static_cast<int>(cores)};
  std::atomic<bool> stopped{false};
  std::vector<std::thread> ts;
  for (std::size_t me = 0; me < cores; ++me)
    ts.emplace_back([&, me] {
      auto& c = h.on(me);
      std::mt19937 rng(static_cast<unsigned>(me));
      auto drain_mail = [&] {
        for (std::size_t from = 0; from < cores; ++from)
          boxes[from * cores + me]->drain([&](void*&& p) noexcept { c.deallocate(p); });
      };
      for (int i = 0; i < rounds; ++i) {
        void* p = c.allocate(16u << (rng() % 6));
        if (!p) { // out of span: give the others time to return ours
          drain_mail();
          (void)c.flush();
          c.collect();
          std::this_thread::yield();
          continue;
        }
        const std::size_t to = rng() % cores;
        if (to == me || !boxes[me * cores + to]->try_push(p))
          c.deallocate(p);
        if (i % 64 == 0) { // the loop's idle point
          drain_mail();
          (void)c.flush();
          c.collect();
        }
      }
      --working;
      // Teardown: keep taking mail and returning until every thread has stopped sending,
      // then flush and collect until nothing moves.
      while (working.load() > 0 || !stopped.load()) {
        drain_mail();
        (void)c.flush();
        c.collect();
        if (working.load() == 0)
          stopped = true;
        std::this_thread::yield();
      }
    });
  for (auto& t : ts)
    t.join();
  // Single-threaded now: the last mail and returns.
  for (int pass = 0; pass < 4; ++pass)
    for (std::size_t me = 0; me < cores; ++me) {
      for (std::size_t from = 0; from < cores; ++from)
        boxes[from * cores + me]->drain([&](void*&& p) noexcept { h.on(me).deallocate(p); });
      (void)h.on(me).flush();
      h.on(me).collect();
    }
  std::uint64_t remote = 0;
  for (std::size_t me = 0; me < cores; ++me) {
    CHECK_EQ(h.on(me).stats().live_bytes, 0u);
    remote += h.on(me).stats().remote_frees;
  }
  CHECK(remote > 1000u); // blocks really crossed cores
}
