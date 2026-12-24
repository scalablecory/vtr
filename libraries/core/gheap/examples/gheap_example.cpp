// A notebook with a bug: a note is deleted, and the autosave still writes to it.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap; // one for the whole program: there is no object to pass

char* new_note(const char* text) {
  void* const room = heap::allocate(std::strlen(text) + 1);
  if (room == nullptr)
    std::exit(1);
  return std::strcpy(static_cast<char*>(room), text);
}

int main() {
  char* const shopping = new_note("bread, milk, coffee");
  char* const autosaved = shopping; // the autosave remembers which note it works on

  heap::deallocate(shopping);      // the user deletes the note
  std::strcpy(autosaved, "bread"); // the bug: the autosave has not heard of it
  char* const call = new_note("call the plumber");

  std::printf("the next note: %s\n", call);
  heap::deallocate(call);
}
