// A test of what a program does when memory runs out: its heap over a provider that refuses
// when it is told to.
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/gheap/system_heap.hpp>
#include <vtr/sim/memory.hpp>

namespace {

// guide: program
// The program: an editor whose text gets more room, or stays as it is when there is none.
template <class Heap>
struct editor {
  char* text = nullptr;
  bool make_room(std::size_t bytes) {
    void* const more = Heap::reallocate(text, bytes); // the text moves along if it has to
    if (more == nullptr)
      return false; // `text` is still good: don't assign the result to it unseen
    text = static_cast<char*>(more);
    return true;
  }
  ~editor() { Heap::deallocate(text); } // nullptr is fine
};
// guide: end

// guide: system
struct test_system {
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
using heap = vtr::gheap::system_heap<test_system>;
// guide: end

const char* answer(bool yes) { return yes ? "yes" : "no"; }

} // namespace

int main() {
  // guide: test
  editor<heap> ed;
  if (!ed.make_room(4'000))
    return 1;
  std::strcpy(ed.text, "Dear reader");

  test_system::memory().fail_after = 0; // from here on the system has nothing left
  std::printf("room for 5 MB, no memory left: %s\n", answer(ed.make_room(5'000'000)));
  std::printf("the text is still there: %s\n", ed.text);

  test_system::memory().fail_after = -1;
  std::printf("room for 5 MB, memory again: %s\n", answer(ed.make_room(5'000'000)));
  std::printf("the text is still there: %s\n", ed.text);
  // guide: end
}
