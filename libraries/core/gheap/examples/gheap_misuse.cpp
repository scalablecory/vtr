// Mistakes with blocks, one a run, on this heap or on the C library's: gheap_misuse.py starts
// this with a heap's name and a mistake's, and prints a table of the answers.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vtr/gheap/linux.hpp>

namespace {

struct c_library {
  static void* allocate(std::size_t bytes) { return std::malloc(bytes); }
  static void deallocate(void* block) {
    void* volatile unseen = block; // a compiler refuses the mistakes it sees
    std::free(unseen);
  }
};

template <class Heap>
void make(std::string_view mistake) {
  // Volatile: knowing malloc, the compiler could drop what is done to a freed block.
  char* volatile text = static_cast<char*>(Heap::allocate(100));

  // guide: mistakes
  if (mistake == "freed twice") {
    Heap::deallocate(text);
    Heap::deallocate(text);
  } else if (mistake == "freed in the middle") {
    Heap::deallocate(text + 16);
  } else if (mistake == "written to after its free") {
    Heap::deallocate(text);
    std::strcpy(text, "too late");
    static_cast<void>(Heap::allocate(100)); // gets the same block
  } else if (mistake == "the same, 50 bytes in") {
    Heap::deallocate(text);
    std::strcpy(text + 50, "too late");
    static_cast<void>(Heap::allocate(100));
  } else if (mistake == "written past its end") {
    std::strcpy(text + 126, "too long");
  }
  // guide: end
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 3)
    return std::puts("usage: gheap_misuse HEAP MISTAKE"), 1;
  if (std::string_view(argv[1]) == "this heap")
    make<vtr::gheap::general_heap>(argv[2]);
  else
    make<c_library>(argv[2]);
}
