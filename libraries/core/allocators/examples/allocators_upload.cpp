// A server that takes measurements from strangers: all uploads together get 64 KiB, and one
// that asks for more is refused, while the server goes on.
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>
#include <vtr/allocators/first_of.hpp>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/core/failure.hpp>

// guide: budget
namespace alloc = vtr::alloc;

constinit alloc::limited<> upload_memory(64 * 1024); // of the pool
using upload =
    std::vector<std::uint32_t, alloc::std_allocator<std::uint32_t, alloc::global<upload_memory>>>;

// `count` is what the stranger says that he will send.
const char* begin(upload& measurements, std::size_t count) {
  try {
    measurements.resize(count);
    return "200 go on";
  } catch (const vtr::out_of_space&) { // above the limit
  } catch (const std::length_error&) { // more than a vector can ever hold
  }
  return "413 too large";
}

int main() {
  upload anna, mallory, ben;
  std::printf("anna, 5,000:              %s\n", begin(anna, 5'000));
  std::printf("mallory, 4,000,000,000:   %s\n", begin(mallory, 4'000'000'000));
  std::printf("ben, 10,000:              %s\n", begin(ben, 10'000));
  std::printf("left: %zu bytes\n", upload_memory.left());
}
// guide: end
