// What makes `shop_counted` of the shop: the same program, and its rings count what they ask the
// kernel for and why (vtr/uring/ring_counts.hpp). For suite_trace.py --count-operations, never
// for a measurement.
//
// The counts lie in the file that VTR_RING_COUNTS names, which tools/perf/ring_counts.py reads
// while the shop runs: a place for each thread that has a ring, in the order in which they came.
// Without that variable each thread has its own, and nobody reads them.
#include <vtr/uring/ring_counts.hpp>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {
// Both are in tools/perf/ring_counts.py too: change both.
constexpr std::size_t threads = 256;
struct alignas(128) place { // 1,152 bytes, so that no two threads write to one cache line
  vtr::uring::ring_counts counts;
};
static_assert(sizeof(place) == 1152);

[[noreturn]] void give_up(const char* why) noexcept {
  std::fprintf(stderr, "shop_counted: VTR_RING_COUNTS: %s\n", why);
  std::_Exit(2);
}

// The places in the file; null without one. They stay until the program ends.
place* shared() noexcept {
  const char* name = std::getenv("VTR_RING_COUNTS");
  if (name == nullptr)
    return nullptr;
  const int fd = ::open(name, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0 || ::ftruncate(fd, threads * sizeof(place)) != 0)
    give_up("this file cannot be written");
  void* at = ::mmap(nullptr, threads * sizeof(place), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  ::close(fd);
  if (at == MAP_FAILED)
    give_up("this file cannot be mapped");
  return static_cast<place*>(at);
}

vtr::uring::ring_counts& place_for_this_thread() noexcept {
  static place* const all = shared();
  static constinit std::atomic<std::size_t> taken = 0;
  static constinit thread_local place own{};
  if (all == nullptr)
    return own.counts;
  const std::size_t mine = taken.fetch_add(1, std::memory_order_relaxed);
  if (mine >= threads)
    give_up("more threads have rings than it has places");
  return all[mine].counts;
}
} // namespace

vtr::uring::ring_counts& vtr::uring::counts_of_this_thread() noexcept {
  static thread_local ring_counts& mine = place_for_this_thread();
  return mine;
}
