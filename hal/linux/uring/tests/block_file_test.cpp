// uring::block_file against the block contract, over a regular file in the test's working
// directory (the build tree), through the page cache and with O_DIRECT; and its refusals:
// bad options, files too small, a file that shrank under it (a short read), a write cut
// short by the file size limit, read-only.
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/block.hpp>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/resource.h>
#include <unistd.h>

using namespace vtr;

namespace {

bool drive(uring::ring& r, task<void> t) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  const auto end = uring::monotonic_clock{}.now() + time::seconds(20);
  while (!hook.done) {
    if (uring::monotonic_clock{}.now() > end)
      return false;
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(100));
  }
  return true;
}

// A scratch file of `bytes` zero bytes, removed at the end.
struct scratch_file {
  explicit scratch_file(std::size_t bytes) {
    char name[] = "block_file_test.XXXXXX";
    const int fd = ::mkstemp(name);
    VTR_ASSERT(fd >= 0);
    VTR_ASSERT(::ftruncate(fd, static_cast<off_t>(bytes)) == 0);
    ::close(fd);
    path = name;
  }
  ~scratch_file() { ::unlink(path.c_str()); }
  std::string path;
};

constexpr std::uint32_t buf_size = 32768, buf_count = 12;

// block_file::open's outcome: the file, or the kind and code it threw.
using io::testing::thrown;
struct opened {
  uring::block_file file;
  thrown kind = thrown::none;
  io::error code{};
};
opened open_file(uring::ring& r, const char* path, const uring::block_options& o = {}) {
  opened out;
  try {
    out.file = uring::block_file::open(r, path, o);
  } catch (const vtr::failure& e) {
    out.kind = io::testing::kind_of(e);
    out.code = e.code();
  }
  return out;
}

struct file_fixture {
  using device_type = uring::block_file;
  static constexpr bool throws_failures = true;
  explicit file_fixture(uring::block_options o = {}, std::size_t bytes = 256 * 4096) : file(bytes) {
    VTR_ASSERT(r.init().has_value());
    auto f = open_file(r, file.path.c_str(), o);
    status = f.kind == thrown::none ? io::result<void>{} : std::unexpected(f.code);
    dev = std::move(f.file);
  }
  uring::sized_ring<64> r;
  scratch_file file;
  uring::block_file dev;
  io::result<void> status;
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
  device_type& device() { return dev; }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() { return pool.available(); }
  bool run(task<void> t) { return drive(r, std::move(t)); }
};

void contract(file_fixture& f) {
  for (const char* name : io::testing::block_case_names) {
    const auto r = io::testing::run_block_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
  }
}

// The device throws its failures (decision 0096): these return a thrown failure's code as
// the status and record its kind here (thrown::none: nothing thrown).
thrown last_thrown = thrown::none;
task<void> read_one(uring::block_file& d, lease l, std::uint64_t lba, io::result<std::size_t>& out,
                    std::uint32_t& committed) {
  last_thrown = thrown::none;
  committed = 0;
  try {
    auto c = co_await d.read_blocks(lba, 1, std::move(l));
    out = c.status;
    committed = c.buffer.size();
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    last_thrown = io::testing::kind_of(e);
  }
}
task<void> write_one(uring::block_file& d, lease l, std::uint64_t lba, io::block_write o,
                     io::result<std::size_t>& out) {
  last_thrown = thrown::none;
  try {
    auto c = co_await d.write_blocks(lba, std::move(l), {}, o);
    out = c.status;
  } catch (const vtr::failure& e) {
    out = std::unexpected(e.code());
    last_thrown = io::testing::kind_of(e);
  }
}

} // namespace

TEST_CASE("uring block_file: passes the block contract through the page cache") {
  file_fixture f;
  REQUIRE(f.status);
  CHECK_EQ(f.dev.geometry().block_count, 2048u); // 1 MiB of 512-byte blocks
  CHECK_EQ(f.dev.geometry().buffer_alignment, 1u);
  CHECK_EQ(f.dev.geometry().queue_depth, 64u);
  contract(f);
}

TEST_CASE("uring block_file: passes the block contract with O_DIRECT and 4096-byte blocks") {
  file_fixture f({.block_size = 4096, .direct = true});
  if (!f.status && f.status.error() == io::error::unsupported)
    SKIP("the build tree's file system does not do O_DIRECT");
  REQUIRE(f.status);
  CHECK(f.dev.geometry().buffer_alignment > 1);
  contract(f);
}

TEST_CASE("uring block_file: writes reach the file at the block's offset") {
  file_fixture f({.block_size = 4096});
  REQUIRE(f.status);
  lease l = f.buffer();
  std::memset(l.append(4096).data(), 0x3c, 4096);
  io::result<std::size_t> st = 0;
  REQUIRE(f.run(write_one(f.dev, std::move(l), 5, io::block_write::fua, st)));
  CHECK(st && *st == 4096u);
  const int fd = ::open(f.file.path.c_str(), O_RDONLY);
  REQUIRE(fd >= 0);
  unsigned char b[2] = {};
  CHECK_EQ(::pread(fd, b, 2, 5 * 4096 - 1), 2);
  ::close(fd);
  CHECK_EQ(b[0], 0u);
  CHECK_EQ(b[1], 0x3cu);
}

TEST_CASE("uring block_file: a file that shrank under it gives a short read: io_failure "
          "thrown, the lease back in its pool") {
  file_fixture f;
  REQUIRE(f.status);
  // The geometry still says 2048 blocks; the file now ends half-way through block 10.
  REQUIRE(::truncate(f.file.path.c_str(), 10 * 512 + 256) == 0);
  io::result<std::size_t> st = 0;
  std::uint32_t committed = 99;
  REQUIRE(f.run(read_one(f.dev, f.buffer(), 10, st, committed)));
  CHECK(st.error() == io::error::io_failure);
  CHECK(last_thrown == thrown::io_failure);
  CHECK_EQ(committed, 0u);
  CHECK_EQ(f.pool.available(), buf_count);
  REQUIRE(f.run(read_one(f.dev, f.buffer(), 9, st, committed)));
  CHECK(st && *st == 512u);
}

TEST_CASE("uring block_file: a write the kernel cuts short (the file size limit) is io_failure") {
  file_fixture f;
  REQUIRE(f.status);
  // RLIMIT_FSIZE half-way through block 10: the kernel writes up to it and returns the
  // short count (beyond it, EFBIG and SIGXFSZ, ignored here).
  struct ::rlimit old{};
  REQUIRE(::getrlimit(RLIMIT_FSIZE, &old) == 0);
  if (old.rlim_max != RLIM_INFINITY && old.rlim_max < 10 * 512 + 256)
    SKIP("the hard file size limit is below the test's");
  const auto old_handler = std::signal(SIGXFSZ, SIG_IGN);
  struct ::rlimit lim = old;
  lim.rlim_cur = 10 * 512 + 256;
  REQUIRE(::setrlimit(RLIMIT_FSIZE, &lim) == 0);
  lease l = f.buffer();
  std::memset(l.append(2 * 512).data(), 0x6b, 2 * 512);
  io::result<std::size_t> st = 0;
  const bool ran = f.run(write_one(f.dev, std::move(l), 10, io::block_write::none, st));
  const thrown short_kind = last_thrown;
  lease whole = f.buffer();
  std::memset(whole.append(512).data(), 0x6c, 512);
  io::result<std::size_t> below = 0;
  const bool ran_below = f.run(write_one(f.dev, std::move(whole), 9, io::block_write::none, below));
  ::setrlimit(RLIMIT_FSIZE, &old);
  std::signal(SIGXFSZ, old_handler);
  REQUIRE(ran);
  CHECK(st.error() == io::error::io_failure);
  CHECK(short_kind == thrown::io_failure);
  REQUIRE(ran_below);
  CHECK(below && *below == 512u); // a whole write under the limit still succeeds
}

TEST_CASE("uring block_file: refuses bad options, small files, other file types, and writes "
          "when read-only") {
  uring::sized_ring<8> r;
  REQUIRE(r.init());
  scratch_file small(511);
  auto refused = open_file(r, small.path.c_str());
  CHECK(refused.kind == thrown::invalid_argument);
  CHECK(refused.code == io::error::invalid_argument);
  scratch_file ok(4096);
  refused = open_file(r, ok.path.c_str(), {.block_size = 768});
  CHECK(refused.kind == thrown::invalid_argument);
  CHECK(refused.code == io::error::invalid_argument);
  refused = open_file(r, ok.path.c_str(), {.block_size = 256});
  CHECK(refused.kind == thrown::invalid_argument);
  refused = open_file(r, ok.path.c_str(), {.max_transfer_blocks = 0});
  CHECK(refused.kind == thrown::invalid_argument);
  refused = open_file(r, "/dev/null");
  CHECK(refused.kind == thrown::invalid_argument);
  CHECK(refused.code == io::error::unsupported);
  refused = open_file(r, "no-such-file-here");
  CHECK(refused.kind == thrown::io_failure); // ENOENT
  CHECK(refused.code == io::error::io_failure);
  // A file that is not a whole number of blocks: the partial block is not addressable.
  scratch_file odd(4096 + 100);
  auto g = open_file(r, odd.path.c_str());
  REQUIRE(g.kind == thrown::none);
  CHECK_EQ(g.file.geometry().block_count, 8u);

  file_fixture ro({.read_only = true});
  REQUIRE(ro.status);
  CHECK(ro.dev.geometry().read_only);
  lease l = ro.buffer();
  l.append(512);
  io::result<std::size_t> st = 0;
  REQUIRE(ro.run(write_one(ro.dev, std::move(l), 0, io::block_write::none, st)));
  CHECK(st.error() == io::error::read_only);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK_EQ(ro.pool.available(), buf_count);
}
