// gheap-linux: blocks of irregular sizes from the process's general heap, by hand and through a
// standard container, with one thread freeing what another allocated.
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap;

int main() {
  auto* text = static_cast<char*>(heap::allocate(20));
  if (text == nullptr)
    return 1;
  std::strcpy(text, "grown in place");
  text = static_cast<char*>(heap::reallocate(text, 5000)); // moved: another size class
  if (text == nullptr)
    return 1;
  std::printf("%s, or not: %zu bytes now\n", text, heap::usable_size(text));

  std::vector<int, vtr::alloc::std_allocator<int, heap>> squares;
  for (int i = 0; i < 1000; ++i)
    squares.push_back(i * i);
  std::printf("the last square is %d\n", squares.back());

  std::thread([text] { heap::deallocate(text); }).join(); // any thread frees any block
  heap::collect(); // at a thread's idle point: takes back what others freed, returns memory
  std::printf("%zu heaps for the threads there were\n", heap::stats().heaps);
  return heap::stats().heaps == 2 ? 0 : 1;
}
