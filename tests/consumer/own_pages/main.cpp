// Names nothing of source.cpp's, so that only the link decides whose pages these are.
#include <vtr/pools/paged_buffer_pool.hpp>

int main() {
  vtr::paged_buffer_pool<> buffers(100);
  return buffers.try_acquire() ? 0 : 1;
}
