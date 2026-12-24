// A test of code that uses the heap: that it does its work and leaves nothing behind, and then
// what it does when memory runs out, over a provider that refuses when it is told to.
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/gheap/linux.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/sim/memory.hpp>

namespace {

// guide: program
// The code under test: a note that grows as the user types.
template <class Heap>
struct note {
  char* text = nullptr;
  std::size_t length = 0;

  bool type(const char* more) {
    const std::size_t added = std::strlen(more);
    void* const room = Heap::reallocate(text, length + added + 1); // moves the text if it must
    if (room == nullptr)
      return false; // `text` is still good, so don't write `text = reallocate(text, ...)`
    text = static_cast<char*>(room);
    std::memcpy(text + length, more, added + 1);
    length += added;
    return true;
  }
  ~note() { Heap::deallocate(text); } // nullptr is fine
};
// guide: end

struct refusing_system {
  using mapped = vtr::alloc::mapped_provider<vtr::alloc::pages_provider,
                                             vtr::alloc::page_size_set{4096, 2 << 20}>;
  using provider = vtr::sim::faulty_provider<mapped>;
  static provider& memory() noexcept {
    static vtr::alloc::pages_provider pages;
    static mapped inner(pages);
    static vtr::sim::rng chance(1);
    static provider faulty(inner, chance);
    return faulty;
  }
  using policy = vtr::gheap::heap_policy<>;
  static policy::hardening::seed keys() noexcept { return {1, 2}; } // for a test only
};

} // namespace

int main() {
  // guide: test
  using heap = vtr::gheap::general_heap;
  {
    note<heap> diary;
    for (int day = 0; day < 1000; ++day)
      if (!diary.type("dear diary\n"))
        return 1;
    std::printf("a thousand days: %zu characters\n", std::strlen(diary.text));
  }
  heap::give_back();
  std::printf("not freed: %zu bytes\n", heap::stats().store.held);
  // guide: end

  note<vtr::gheap::system_heap<refusing_system>> last;
  bool kept = last.type("dear diary\n");
  refusing_system::memory().fail_after = 0; // from here on the system has nothing left
  int typed = 1;
  while (typed < 1'000'000 && last.type("dear diary\n"))
    ++typed;
  kept = kept && typed < 1'000'000 && last.length == std::strlen("dear diary\n") * typed &&
         std::strlen(last.text) == last.length;
  std::printf("no memory left: %s\n", kept ? "refused, and the text is whole" : "wrong");
}
