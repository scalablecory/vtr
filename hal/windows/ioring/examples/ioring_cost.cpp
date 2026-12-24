// What reading a file takes: calls to Windows, with 1 to 32 reads under way, and memory.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace iocp = vtr::iocp;
namespace ioring = vtr::ioring;

namespace {

using frames = vtr::testing::counting_frames;
constexpr std::uint32_t page_size = 4096;
constexpr std::uint64_t pages = 256;

// guide: read
// Reads pages until none is left. `next` is shared by all that run side by side.
vtr::task<void> read_pages(std::allocator_arg_t, frames&, ioring::block_file& file,
                           vtr::buffer_pool& buffers, std::uint64_t& next) {
  try {
    while (next < pages) {
      const auto got = co_await file.read_blocks(next++, 1, buffers.try_acquire());
      if (!got.status)
        co_return;
    }
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
  }
}
// guide: end

void measure(const std::filesystem::path& path) {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{page_size};
  ioring::ring ring(port);
  const std::u8string name = path.u8string();
  auto file = ioring::block_file::open(ring, reinterpret_cast<const char*>(name.c_str()),
                                       {.block_size = page_size});

  frames counted;
  for (const int readers : {1, 8, 32}) {
    const auto before = ring.stats().submissions;
    std::uint64_t next = 0;
    for (int i = 0; i < readers; ++i)
      loop.spawn(read_pages(std::allocator_arg, counted, file, buffers, next));
    vtr::exec::drain(loop, port);
    std::printf("%2d at a time: %d pages in %3d calls\n", readers, static_cast<int>(pages),
                static_cast<int>(ring.stats().submissions - before));
  }
  std::printf("a reader's frame: %zu bytes, once\n", counted.largest);
  std::printf("the file object:  %zu bytes\n", sizeof file);
}

} // namespace

int main() {
  const auto path = std::filesystem::temp_directory_path() / "vtr_ioring_cost.tmp";
  const std::vector<char> empty(pages * page_size);
  std::ofstream(path, std::ios::binary).write(empty.data(), pages * page_size);
  try {
    measure(path);
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
  }
  std::filesystem::remove(path);
}
