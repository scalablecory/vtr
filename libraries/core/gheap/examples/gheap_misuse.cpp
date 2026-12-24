// Six mistakes with blocks, one a run: gheap_misuse.py starts this with each one's name and
// prints how the heap answered.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap;

int main(int argc, char** argv) {
  const std::string_view mistake = argc > 1 ? argv[1] : "";
  auto* const text = static_cast<char*>(heap::allocate(100));
  if (text == nullptr)
    return 1;

  // guide: mistakes
  if (mistake == "freed twice") {
    heap::deallocate(text);
    heap::deallocate(text);
  } else if (mistake == "freed in the middle") {
    heap::deallocate(text + 16);
  } else if (mistake == "freed with a wrong size") {
    heap::deallocate(text, 1000, vtr::alloc::natural);
  } else if (mistake == "malloc's block freed here") {
    heap::deallocate(std::malloc(100));
  } else if (mistake == "written to after its free") {
    heap::deallocate(text);
    std::strcpy(text, "too late");
    static_cast<void>(heap::allocate(100)); // gets the same block, and looks at it
  } else if (mistake == "written past its end") {
    std::memset(text, 'x', heap::usable_size(text) + 8);
  }
  // guide: end
  std::puts("nothing noticed");
}
