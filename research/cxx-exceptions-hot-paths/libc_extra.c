// The C library the tree's units call beyond ../cxx-exceptions-rtti-noos/stubs.c
// (std::string_view::find calls memchr).
#include <stddef.h>

void* memchr(const void* s, int c, size_t n) {
  const unsigned char* p = s;
  for (; n; --n, ++p)
    if (*p == (unsigned char)c) return (void*)p;
  return 0;
}
