// A notebook with a bug: a note is deleted, and the autosave still writes to it.
#include <cstdio>
#include <cstring>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap; // one for the whole program: there is no object to pass

int main() {
  auto* const shopping = static_cast<char*>(heap::allocate(40));
  char* const autosaved = shopping; // the autosave remembers which note it works on
  std::strcpy(shopping, "milk, coffee");

  heap::deallocate(shopping);      // the user deletes the note
  std::strcpy(autosaved, "bread"); // the bug: the autosave has not heard of it

  auto* const call = static_cast<char*>(heap::allocate(40));
  std::printf("the next note: %s\n", std::strcpy(call, "call the plumber"));
  heap::deallocate(call);
}
