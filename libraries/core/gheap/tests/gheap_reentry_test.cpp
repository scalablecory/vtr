// A thread's first call while the C library itself allocates from the heap: registering the
// heap's exit hook calls __cxa_thread_atexit, which glibc allocates in, and behind a malloc
// that is this heap that is a call back into it. This binary defines the function itself, so
// that the call back happens whatever the C library does. Not under a sanitizer, whose runtime
// defines it too.
#include "heap_fixture.hpp"

#include <atomic>
#include <cstring>
#include <thread>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace gheap_test;

namespace {

struct behind_malloc {
  using provider = recording_provider;
  using policy = gheap::heap_policy<alloc::concurrent, gheap::hardened>;
  static provider& memory() noexcept {
    static provider* const one = new provider;
    return *one;
  }
  static policy::hardening::seed keys() noexcept { return test_seed<policy>(); }
};
using heap = gheap::system_heap<behind_malloc>;

std::atomic<int> registered{0}, refused{0};

} // namespace

extern "C" int __cxa_thread_atexit_impl(void (*)(void*), void*, void*) noexcept;
extern "C" int __cxa_thread_atexit(void (*destroy)(void*), void* object, void* module) noexcept {
  ++registered;
  void* const kept = heap::allocate(40); // as glibc's entry in the thread's list
  void* const passing = heap::allocate(500);
  if (kept == nullptr || passing == nullptr)
    ++refused;
  heap::deallocate(passing);
  heap::deallocate(kept);
  return __cxa_thread_atexit_impl(destroy, object, module);
}

TEST_CASE("gheap reentry: a thread called back in the middle of its first call has one heap") {
  void* left = nullptr;
  for (int round = 0; round < 10; ++round) {
    const int before = registered.load();
    std::thread([&] {
      heap::deallocate(left);
      left = heap::allocate(100);
      std::memset(left, round, 100);
    }).join();
    CHECK(registered.load() > before); // or nothing was tested
  }
  CHECK_EQ(refused.load(), 0);
  // The call back borrows a heap and gives it back, for the call it interrupts to take: were
  // one left behind each time, there would be ten.
  CHECK_EQ(heap::stats().heaps, 1u);
  heap::deallocate(left);
  heap::give_back();
  CHECK_EQ(heap::stats().store.held, 0u);
}
