// A notebook with a bug: a note is deleted, and the autosave still writes to it. Nothing in it
// knows of vtr.
#include <cstdio>
#include <cstdlib>
#include <cstring>

char* new_note(const char* text) {
  char* const note = static_cast<char*>(std::malloc(100));
  if (note == nullptr)
    std::exit(1);
  return std::strcpy(note, text);
}

int main() {
  char* const shopping = new_note("bread, milk, coffee");
  // Hidden from the compiler, which sees the bug here, though not in a real program.
  char* volatile autosaved = shopping; // the autosave remembers which note it works on

  std::free(shopping);             // the user deletes the note
  std::strcpy(autosaved, "bread"); // the bug: the autosave has not heard of it
  char* const call = new_note("call the plumber");
  std::strcpy(autosaved, "milk"); // and once more

  std::printf("the next note: %s\n", call);
  std::free(call);
}
