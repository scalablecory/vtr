#include <cstdio>
#include <vtr/pools/paged_buffer_pool.hpp>

int main() {
  const vtr::lease none;
  std::puts(none ? "a buffer" : "no buffer");
}
