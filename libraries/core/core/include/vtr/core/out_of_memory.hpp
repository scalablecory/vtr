// How a program ends that has no memory left (decision 0295): each source of memory calls
// out_of_memory where it has none to give, so nobody above it ever sees that. The panic's
// message is "out of memory: page heap, 2097152 bytes": the source, and how much it was asked
// for. It is put together on the stack: nothing here allocates or waits.
#pragma once

#include <cstddef>
#include <vtr/core/panic.hpp>

namespace vtr {

// Never returns. `source` names what had no memory, in a few words (past 47 characters it is
// cut); `bytes` is the size of the one request. Call it with no lock held that printing could
// want, and only where memory is out: a configured limit, a full queue and a full card are
// answers to the caller.
[[noreturn, gnu::cold, gnu::noinline]] inline void out_of_memory(const char* source,
                                                                 std::size_t bytes) noexcept {
  char text[96];
  std::size_t used = 0;
  const auto add = [&](const char* part, std::size_t most) noexcept {
    for (; *part != '\0' && most != 0; --most)
      text[used++] = *part++;
  };
  add("out of memory: ", 15);
  add(source, 47);
  add(", ", 2);
  char digits[3 * sizeof bytes];
  std::size_t first = sizeof digits;
  do {
    digits[--first] = static_cast<char>('0' + bytes % 10);
    bytes /= 10;
  } while (bytes != 0);
  while (first != sizeof digits)
    text[used++] = digits[first++];
  add(" bytes", 6);
  text[used] = '\0';
  vtr::panic(text);
}

// For who knows only that memory was out, and not how much was asked for: a std::bad_alloc
// does not say (vtr/core/bad_alloc.hpp). The message is "out of memory: operator new".
[[noreturn, gnu::cold, gnu::noinline]] inline void out_of_memory(const char* source) noexcept {
  char text[64] = "out of memory: ";
  for (std::size_t used = 15; *source != '\0' && used != sizeof text - 2; ++used)
    text[used] = *source++;
  vtr::panic(text);
}

} // namespace vtr
