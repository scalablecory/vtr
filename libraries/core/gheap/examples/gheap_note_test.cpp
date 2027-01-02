// A test of code that uses the heap: that it does its work and leaves nothing behind.
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vtr/gheap/linux.hpp>

namespace {

// guide: program
// The code under test: a note that grows as the user types.
template <class Heap>
struct note {
  char* text = nullptr;
  std::size_t length = 0;

  void type(const char* more) {
    const std::size_t added = std::strlen(more);
    void* const room = Heap::reallocate(text, length + added + 1); // moves the text if it must
    text = static_cast<char*>(room);
    std::memcpy(text + length, more, added + 1);
    length += added;
  }
  ~note() { Heap::deallocate(text); } // nullptr is fine
};
// guide: end

} // namespace

int main() {
  // guide: test
  using heap = vtr::gheap::general_heap;
  {
    note<heap> diary;
    for (int day = 0; day < 1000; ++day)
      diary.type("dear diary\n");
    std::printf("a thousand days: %zu characters\n", std::strlen(diary.text));
  }
  heap::give_back();
  std::printf("not freed: %zu bytes\n", heap::stats().store.held);
  // guide: end
}
