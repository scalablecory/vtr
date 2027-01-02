// An image that takes memory until there is none: it has to end with the name of what had none,
// and never reach its last line. OUT_OF_BUFFERS takes the buffers of a fixed pool, else it is the
// page heap's pages.
#include <cstddef>
#include <vtr/allocators/pages.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

namespace {
constexpr std::size_t most = 1 << 16; // more than either has

#ifdef OUT_OF_BUFFERS
fixed_buffer_pool<2048, 4> buffers;
lease taken[8];
void take(std::size_t n) { taken[n % 8] = buffers.try_acquire(); }
#else
void take(std::size_t) { (void)alloc::pages::allocate(std::size_t{1} << 20); }
#endif
} // namespace

int platform::app_main() noexcept {
  platform::print("taking memory\n");
  for (std::size_t n = 0; n < most; ++n)
    take(n);
  platform::print("still here\n");
  return 0;
}
