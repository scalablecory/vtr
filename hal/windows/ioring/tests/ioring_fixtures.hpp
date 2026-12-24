// What the I/O ring tests share: a loop with nothing but the port, a file on a ring, and
// reads of a pipe through the same operations.
#pragma once

#include "ioring_scratch_file.hpp"

#include <cstring>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::ioring::testing {

using io::testing::kind_of;
using io::testing::thrown;

inline time::instant now() { return iocp::monotonic_clock{}.now(); }

// Runs `t` to its end with nothing but the port; false when it takes longer than 20 s.
inline bool drive(iocp::port& p, task<void> t) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  const auto end = now() + time::seconds(20);
  while (!hook.done) {
    if (now() > end)
      return false;
    p.wait(now() + time::milliseconds(100));
  }
  return true;
}
// Turns the loop until `done()`, for at most a second.
template <class F>
bool turn_until(iocp::port& p, F done) {
  for (int i = 0; i < 100 && !done(); ++i)
    p.wait(now() + time::milliseconds(10));
  return done();
}

// Replaces one of the ring's Windows functions, and puts it back when it goes.
template <class F>
struct replaced {
  F& member;
  F before;
  replaced(F& which, std::type_identity_t<F> by) : member(which), before(which) { member = by; }
  replaced(const replaced&) = delete;
  replaced& operator=(const replaced&) = delete;
  ~replaced() { member = before; }
};

// How an operation ended. `code` holds only when `status` does not.
struct ending {
  bool done = false;
  std::optional<std::size_t> status;
  io::error code{};
  thrown kind = thrown::none;
};

inline void note(ending* out, const io::completion<std::size_t>& c) {
  if (c.status)
    out->status = *c.status;
  else
    out->code = c.status.error();
}
inline void note(ending* out, const io::outcome<void>& r) {
  if (r)
    out->status = 0;
  else
    out->code = r.error();
}
inline void note(ending* out, const vtr::failure& e) {
  out->code = e.code();
  out->kind = kind_of(e);
}

// One block's read, a whole lease's write, and a flush, each noted in `out`.
inline task<void> read_into(block_file& f, std::uint64_t block, lease to, ending* out) {
  *out = {};
  try {
    note(out, co_await f.read_blocks(block, 1, std::move(to)));
  } catch (const vtr::failure& e) {
    note(out, e);
  }
  out->done = true;
}
inline task<void> write_from(block_file& f, std::uint64_t block, lease from, ending* out,
                             io::block_write how = io::block_write::none) {
  *out = {};
  try {
    note(out, co_await f.write_blocks(block, std::move(from), {}, how));
  } catch (const vtr::failure& e) {
    note(out, e);
  }
  out->done = true;
}
inline task<void> flush_all(block_file& f, ending* out) {
  *out = {};
  try {
    note(out, co_await f.flush());
  } catch (const vtr::failure& e) {
    note(out, e);
  }
  out->done = true;
}

// Opening's outcome: the file, or the kind and code it threw.
struct opened_file {
  block_file file;
  thrown kind = thrown::none;
  io::error code{};
};
inline opened_file open_file(ring& r, const char* path, const block_options& o = {}) {
  opened_file out;
  try {
    out.file = block_file::open(r, path, o);
  } catch (const vtr::failure& e) {
    out.kind = kind_of(e);
    out.code = e.code();
  }
  return out;
}

constexpr std::uint32_t buffer_size = 32768;
constexpr std::uint32_t buffer_count = 12;

// A file of 256 blocks of 4 KiB on a ring; the block contract's fixture.
struct file_fixture {
  using device_type = block_file;
  explicit file_fixture(const block_options& o = {}, const ring_options& ro = {},
                        const std::string& folder = {})
      : scratch(256 * 4096, folder), files(events, ro),
        dev(block_file::open(files, scratch.path(), o)) {}
  iocp::port events;
  scratch_file scratch;
  ring files;
  block_file dev;
  alignas(4096) std::byte memory[buffer_pool::memory_required(buffer_size, buffer_count)];
  buffer_pool pool{memory, buffer_size, buffer_count};
  device_type& device() { return dev; }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const { return pool.available(); }
  bool run(task<void> t) { return drive(events, std::move(t)); }
  lease filled(std::uint32_t bytes, int value) {
    lease one = pool.try_acquire();
    std::memset(one.append(bytes).data(), value, bytes);
    return one;
  }
};

// One 512-byte read of a pipe as a ring's operation. It ends short, so a read that is served
// throws io_failure; what these tests look at is when it ends, and what else it touches.
struct pipe_reads {
  explicit pipe_reads(ring& on) : file(on, source.reader) {}
  pipe source;
  file_handle file;
  task<void> read(lease to, ending* out, io::cancel_token stop = {}) {
    const io::block_geometry g{.block_size = 512, .block_count = 1024};
    *out = {};
    try {
      note(out, co_await io::slot_awaiter<block_read_ops>(
                    file.owner(), std::move(to), {&file, g, 0, 1, io::block_write::none}, stop));
    } catch (const vtr::failure& e) {
      note(out, e);
    }
    out->done = true;
  }
};

} // namespace vtr::ioring::testing
