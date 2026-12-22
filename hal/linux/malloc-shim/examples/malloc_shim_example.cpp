// malloc-shim: a program that links it allocates as it always did, and may ask whose the
// blocks are.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/malloc_shim/malloc_shim.hpp>

int main() {
  const std::string text(1000, 'x'); // new calls malloc
  void* const block = std::calloc(10, 100);
  const bool ours = vtr::malloc_shim::owns(text.data()) && vtr::malloc_shim::owns(block);
  std::free(block);
  std::printf("malloc is %s's, with %zu heap(s)\n", ours ? "the general heap" : "the C library",
              vtr::malloc_shim::stats().heaps);
  return ours ? 0 : 1;
}
