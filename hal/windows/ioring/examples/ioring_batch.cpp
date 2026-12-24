// Writes 200 pages, four at a time, and then has the disk keep them all with one flush.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace iocp = vtr::iocp;
namespace ioring = vtr::ioring;

namespace {

constexpr std::uint32_t page_size = 4096;
constexpr std::uint64_t pages = 200;

// guide: batch
struct batch {
  ioring::block_file file;
  vtr::paged_buffer_pool<> buffers{page_size};
  std::uint64_t next = 0;
  bool all_written = true;

  // True once every page is on the disk.
  vtr::task<bool> save() {
    co_await vtr::when_all(write_pages(), write_pages(), write_pages(), write_pages());
    if (!all_written)
      co_return false;
    const auto kept = co_await file.flush(); // for the writes that have ended, so after them
    co_return kept.has_value();
  }

  vtr::task<void> write_pages() {
    while (next < pages) {
      const std::uint64_t number = next++;
      vtr::lease page = buffers.try_acquire();
      if (page)
        std::memset(page.append(page_size).data(), static_cast<int>(number), page_size);
      const auto done = co_await file.write_blocks(number, std::move(page));
      if (!done.status)
        all_written = false;
    }
  }
};
// guide: end

vtr::task<void> save(batch& all, const ioring::ring& ring) {
  try {
    const bool kept = co_await all.save();
    std::printf("%s, with %d flush(es)\n", kept ? "on the disk" : "not saved",
                static_cast<int>(ring.stats().flushes));
  } catch (const vtr::failure& e) { // of any of the writes, or of the flush
    std::printf("not saved: %s\n", e.what());
  }
}

void run(const std::filesystem::path& path) {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  ioring::ring ring(port);
  const std::u8string name = path.u8string();
  batch all{ioring::block_file::open(ring, reinterpret_cast<const char*>(name.c_str()),
                                     {.block_size = page_size})};
  vtr::exec::run(loop, save(all, ring), port);
}

} // namespace

int main() {
  const auto path = std::filesystem::temp_directory_path() / "vtr_ioring_batch.tmp";
  const std::vector<char> empty(pages * page_size);
  std::ofstream(path, std::ios::binary).write(empty.data(), pages * page_size);
  try {
    run(path);
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
  }
  std::filesystem::remove(path);
}
