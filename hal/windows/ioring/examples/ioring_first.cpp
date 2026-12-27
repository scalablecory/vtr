// Makes a file of 256 pages, each of which begins with its own number, and then checks it and
// names the pages that are damaged. Sixteen of them are under way at a time, all on one thread.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace iocp = vtr::iocp;
namespace ioring = vtr::ioring;

namespace {

constexpr std::uint32_t page_size = 4096;

struct page_file {
  ioring::block_file file;
  vtr::paged_buffer_pool<> buffers{page_size};
  std::uint64_t next = 0; // the page that nobody has taken yet
  int checked = 0;

  // Each takes one page after the other until none is left. Several run side by side.
  vtr::task<void> write_pages() {
    try {
      while (next < file.geometry().block_count) {
        const std::uint64_t number = next++;
        const std::uint64_t written = number == 77 ? 0 : number; // one page is damaged
        vtr::lease page = buffers.try_acquire();
        if (page) {
          const auto bytes = page.append(page_size);
          std::memset(bytes.data(), 0, bytes.size());
          std::memcpy(bytes.data(), &written, sizeof written);
        }
        (void)co_await file.write_blocks(number, std::move(page));
      }
    } catch (const vtr::failure& e) { // the disk, or no memory for a buffer
      std::printf("%s\n", e.what());
    }
  }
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
    } catch (const vtr::failure& e) {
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

void run(const std::filesystem::path& path) {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  ioring::ring ring(port);
  {
    page_file made{
        ioring::block_file::create(ring, path, {.blocks = 256, .block_size = page_size})};
    for (int i = 0; i < 16; ++i)
      loop.spawn(made.write_pages());
    vtr::exec::drain(loop, port); // until every spawned task has ended
  }

  const auto calls_before = ring.stats().submissions;
  page_file all{ioring::block_file::open(ring, path, {.block_size = page_size})};
  for (int i = 0; i < 16; ++i)
    loop.spawn(all.check_pages());
  vtr::exec::drain(loop, port);
  std::printf("%d pages checked, in %d calls to Windows\n", all.checked,
              static_cast<int>(ring.stats().submissions - calls_before));
}

} // namespace

int main() {
  const auto path = std::filesystem::temp_directory_path() / "vtr_ioring_first.tmp";
  std::filesystem::remove(path); // of a run that was broken off
  try {
    run(path);
    run(path); // the file is there already
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
    if (e.is(ioring::error::exists))
      std::printf("so it is not made again, and nothing in it is lost\n");
  }
  std::filesystem::remove(path);
}
