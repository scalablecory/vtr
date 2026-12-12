// The coherent-memory test on every core (phase 13b): all the cores the tree describes,
// started by PSCI or the spin table, work on shared memory at once.
// - An atomic counter every core increments (load-exclusive and store-exclusive, or LSE
//   atomics: either needs the cores' caches coherent and the memory inner shareable).
// - A plain counter behind a spinlock (acquire and release ordering of ordinary stores).
// - Rounds behind a barrier: in round r each core writes r into its own word of one shared
//   cache line (false sharing: the line moves between the cores every round) and into a
//   line of its own, then after the barrier reads every core's words and checks them.
// The boot core checks the totals and that every core reported.
#include <atomic>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;

constexpr unsigned increments = 20000, rounds = 300;

struct alignas(64) own_line {
  volatile std::uint64_t value = 0;
};
alignas(64) volatile std::uint64_t shared_line[platform::max_cores] = {}; // one cache line for 8
own_line own[platform::max_cores];
std::atomic<std::uint64_t> counter{0};
std::atomic<bool> lock{false};
std::uint64_t locked_counter = 0; // only under `lock`
std::atomic<unsigned> errors{0}, finished{0};
std::atomic<unsigned> arrived{0}, generation{0};
unsigned expected = 1;
std::uint64_t seen_ids[platform::max_cores] = {};

// A sense-reversing barrier for `expected` cores.
void barrier() noexcept {
  const unsigned gen = generation.load(std::memory_order_acquire);
  if (arrived.fetch_add(1, std::memory_order_acq_rel) + 1 == expected) {
    arrived.store(0, std::memory_order_relaxed);
    generation.store(gen + 1, std::memory_order_release);
    return;
  }
  while (generation.load(std::memory_order_acquire) == gen)
    platform::cpu::pause();
}

void work(unsigned core) noexcept {
  seen_ids[core] = platform::this_core_id();
  barrier();
  for (unsigned i = 0; i < increments; ++i) {
    counter.fetch_add(1, std::memory_order_relaxed);
    while (lock.exchange(true, std::memory_order_acquire))
      platform::cpu::pause();
    ++locked_counter;
    lock.store(false, std::memory_order_release);
  }
  barrier();
  for (unsigned r = 1; r <= rounds; ++r) {
    shared_line[core] = r * 16 + core;
    own[core].value = r * 16 + core;
    barrier();
    for (unsigned c = 0; c < expected; ++c)
      if (shared_line[c] != r * 16 + c || own[c].value != r * 16 + c)
        errors.fetch_add(1, std::memory_order_relaxed);
    barrier(); // nobody writes round r + 1 before everyone has read round r
  }
  finished.fetch_add(1, std::memory_order_acq_rel);
}
} // namespace

int vtr::platform::app_main() noexcept {
  expected = platform::cores(); // stored before any core starts: they read it
  const unsigned n = platform::start_cores(expected, &work);
  platform::print("coherence: %u of %u cores started\n", n, expected);
  if (n != expected)
    return 1;
  work(0);
  const auto deadline = platform::clock{}.now() + time::seconds(30);
  while (finished.load(std::memory_order_acquire) < n && platform::clock{}.now() < deadline)
    platform::cpu::pause();
  const std::uint64_t want = std::uint64_t{n} * increments;
  bool ok = finished.load(std::memory_order_acquire) == n && counter.load() == want &&
            locked_counter == want && errors.load() == 0;
  for (unsigned c = 0; c < n; ++c)
    for (unsigned d = 0; d < c; ++d)
      ok = ok && seen_ids[c] != seen_ids[d]; // each a different core
  platform::print("coherence: %u cores, atomic %llu and locked %llu of %llu, %u rounds, %u "
                  "mismatches\n",
                  n, static_cast<unsigned long long>(counter.load()),
                  static_cast<unsigned long long>(locked_counter),
                  static_cast<unsigned long long>(want), rounds, errors.load());
  platform::print(ok ? "coherence ok\n" : "coherence FAILED\n");
  return ok ? 0 : 1;
}
