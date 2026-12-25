// A disk image as a block device, for code that keeps data on blocks (a file system, a log):
// uring_disk IMAGE... For each image it asks the first block for its mark and writes a note into
// the second block only of an image that carries it. An image that does not exist yet is made, 64
// KiB, with the mark.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <string_view>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/block.hpp>

namespace io = vtr::io;
namespace uring = vtr::uring;

namespace {

constexpr std::string_view mark = "uring guide disk\n";

// Makes the image when nothing is at `path` (noreplace: a file already there, whoever's,
// is left as it is): 128 blocks of zeros, the mark in the first.
void make_if_absent(const char* path) {
  std::ofstream image(path, std::ios::binary | std::ios::noreplace);
  if (!image)
    return;
  image.write(mark.data(), static_cast<std::streamsize>(mark.size()));
  image.seekp(64 * 1024 - 1);
  image.put('\0');
}

// guide: disk
// Whether the image's first block starts with the mark; nothing when the block could not be
// read now (no memory for it). The mark says only that this program made the image: a file
// of somebody else's that starts with the same bytes would be taken for one.
vtr::task<std::optional<bool>> marked(uring::block_file& disk, vtr::buffer_pool& buffers) {
  vtr::lease block = buffers.try_acquire();
  if (block.empty()) // an empty buffer is refused (invalid_argument), not "no memory"
    co_return std::nullopt;
  auto read = co_await disk.read_blocks(0, 1, std::move(block));
  if (!read.status)
    co_return std::nullopt;
  const auto got = read.buffer.bytes();
  co_return got.size() >= mark.size() && std::memcmp(got.data(), mark.data(), mark.size()) == 0;
}

// Writes the note to block 1, on the medium when the write completes, and reads it back.
vtr::task<void> keep_note(uring::block_file& disk, vtr::buffer_pool& buffers,
                          std::string_view note) {
  vtr::lease block = buffers.try_acquire();
  if (block.empty() || block.tailroom() < disk.geometry().block_size ||
      note.size() > disk.geometry().block_size) {
    std::printf("  no memory for a block\n");
    co_return;
  }
  block.append(note);
  const auto rest =
      block.append(disk.geometry().block_size - static_cast<std::uint32_t>(note.size()));
  std::memset(rest.data(), 0, rest.size()); // a pool's buffer holds what it held before
  auto wrote = co_await disk.write_blocks(1, std::move(block), {}, io::block_write::fua);
  if (!wrote.status) {
    std::printf("  not written: %s\n", io::to_string(wrote.status.error()).data());
    co_return;
  }
  vtr::lease back = buffers.try_acquire();
  if (back.empty())
    co_return; // written, but no memory to read it back now
  auto read = co_await disk.read_blocks(1, 1, std::move(back));
  if (read.status)
    std::printf("  block 1 reads: %.*s\n", static_cast<int>(note.size()),
                reinterpret_cast<const char*>(read.buffer.bytes().data()));
}
// guide: end

// guide: visit
vtr::task<void> visit(uring::ring& ring, vtr::buffer_pool& buffers, const char* path) {
  try {
    // One open for the look and the write: the mark is checked on the file that is written.
    auto disk = uring::block_file::open(ring, path);
    const io::block_geometry g = disk.geometry();
    std::printf("  %llu blocks of %u bytes\n", static_cast<unsigned long long>(g.block_count),
                g.block_size);
    const std::optional<bool> ours = co_await marked(disk, buffers);
    if (!ours) {
      std::printf("  could not read its first block now: left alone\n");
      co_return;
    }
    if (!*ours) {
      std::printf("  no mark: not ours, left alone\n");
      co_return;
    }
    co_await keep_note(disk, buffers, "the kettle is on");
  } catch (const vtr::failure& f) { // a file missing, too small or forbidden; a failed device
    std::printf("  failed: %s\n", f.what());
  }
}
// guide: end

vtr::task<void> visit_all(uring::ring& ring, vtr::buffer_pool& buffers, int count, char** paths) {
  for (int i = 0; i < count; ++i) {
    const std::string_view path = paths[i];
    const std::string_view name = path.substr(path.rfind('/') + 1);
    std::printf("%.*s:\n", static_cast<int>(name.size()), name.data());
    co_await visit(ring, buffers, paths[i]);
  }
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::puts("usage: uring_disk IMAGE...");
    return 2;
  }
  uring::ring ring;
  if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  make_if_absent(argv[1]);
  uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{4096}; // a block of any device's size
  vtr::exec::run(loop, visit_all(ring, buffers, argc - 1, argv + 1), ring);
}
