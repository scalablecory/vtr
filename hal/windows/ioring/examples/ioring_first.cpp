// Checks a file of 256 pages, each of which begins with its own number, and names those that
// are damaged. Sixteen reads are under way at a time, all on one thread.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace iocp = vtr::iocp;
namespace ioring = vtr::ioring;

namespace {

constexpr std::uint32_t page_size = 4096;

// The library opens files that exist. Making one is up to the program.
void make_file(const std::filesystem::path& path) {
  std::ofstream out(path, std::ios::binary);
  std::vector<char> page(page_size);
  for (std::uint64_t number = 0; number < 256; ++number) {
    const std::uint64_t written = number == 77 ? 0 : number; // one page is damaged
    std::memcpy(page.data(), &written, sizeof written);
    out.write(page.data(), page_size);
  }
}

struct checker {
  ioring::block_file file;
  vtr::paged_buffer_pool<> buffers{page_size};
  std::uint64_t next = 0; // the page that nobody has taken yet
  int checked = 0;

  // Takes one page after the other until none is left. Several of these run side by side.
  vtr::task<void> check_pages() {
    try {
      while (next < file.geometry().block_count) {
        const std::uint64_t number = next++;
        const auto got = co_await file.read_blocks(number, 1, buffers.try_acquire());
        if (!got.status) { // more reads at once than the ring has places
          std::printf("page %d was not read\n", static_cast<int>(number));
          co_return;
        }
        look_at(number, got.buffer.bytes());
      }
    } catch (const vtr::failure& e) { // the disk, or no memory for a buffer
      std::printf("%s\n", e.what());
    }
  }
  void look_at(std::uint64_t number, std::span<const std::byte> page) {
    std::uint64_t written = 0;
    std::memcpy(&written, page.data(), sizeof written);
    if (written != number)
      std::printf("page %d is damaged\n", static_cast<int>(number));
    ++checked;
  }
};

void check(const std::filesystem::path& path) {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  ioring::ring ring(port);

  const std::u8string name = path.u8string(); // open() takes a name in UTF-8
  checker all{ioring::block_file::open(ring, reinterpret_cast<const char*>(name.c_str()),
                                       {.block_size = page_size})};
  for (int i = 0; i < 16; ++i)
    loop.spawn(all.check_pages());
  vtr::exec::drain(loop, port); // until every spawned task has ended
  std::printf("%d pages checked, in %d calls to Windows\n", all.checked,
              static_cast<int>(ring.stats().submissions));
}

} // namespace

int main() {
  const auto path = std::filesystem::temp_directory_path() / "vtr_ioring_first.tmp";
  make_file(path);
  try {
    check(path);
  } catch (const vtr::failure& e) { // no such file, or a Windows without I/O rings
    std::printf("%s\n", e.what());
  }
  std::filesystem::remove(path);
}
