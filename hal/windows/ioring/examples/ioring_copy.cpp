// Copies a file block by block through a ring, with no executor: the port is the loop. Four
// tasks copy side by side, and each pass gives Windows all their requests in one call. The
// program makes its own source file and compares the copy with it.
#include "../tests/ioring_scratch_file.hpp"

#include <cstdio>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {
constexpr std::uint32_t block = 4096;
constexpr std::uint64_t blocks = 64;
vtr::fixed_buffer_pool<block, 8> pool;

struct copy_state {
  vtr::ioring::block_file from, to;
  std::uint64_t next = 0; // the block nobody has taken yet
  int running = 0;
  bool failed = false;
};

vtr::task<void> copy_blocks(copy_state& s) {
  try {
    while (s.next < blocks && !s.failed) {
      const std::uint64_t at = s.next++;
      auto got = co_await s.from.read_blocks(at, 1, pool.try_acquire());
      if (!got.status) {
        s.failed = true;
        break;
      }
      auto put = co_await s.to.write_blocks(at, std::move(got.buffer));
      if (!put.status)
        s.failed = true;
    }
  } catch (const vtr::failure&) { // the disk's errors
    s.failed = true;
  }
  --s.running;
}
} // namespace

int main() {
  vtr::iocp::port port;
  vtr::ioring::testing::scratch_file source(blocks * block), target(blocks * block);
  for (std::uint64_t i = 0; i < blocks; ++i)
    source.put(i * block, "a block");
  vtr::ioring::ring ring(port);
  const vtr::ioring::block_options options{.block_size = block};
  copy_state s{.from = vtr::ioring::block_file::open(ring, source.path(), options),
               .to = vtr::ioring::block_file::open(ring, target.path(), options)};
  for (int i = 0; i < 4; ++i) {
    ++s.running;
    if (!vtr::start_detached(copy_blocks(s))) { // no memory for its frame
      --s.running;
      s.failed = true;
    }
  }
  while (s.running != 0)
    port.wait(vtr::time::instant::max());
  bool same = !s.failed;
  for (std::uint64_t i = 0; i < blocks; ++i)
    same = same && target.byte_at(i * block) == 'a';
  std::printf("%s: %llu blocks in %llu submissions\n", same ? "copied" : "failed",
              static_cast<unsigned long long>(blocks),
              static_cast<unsigned long long>(ring.stats().submissions));
  return same ? 0 : 1;
}
