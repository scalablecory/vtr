# ioring: files beside your sockets, on one thread

A server that waits for its clients on one thread must not wait for the disk there. With
`ReadFile` on that thread, everybody waits while one page is fetched. The usual ways out
are a second thread, or overlapped calls with a structure for each that must outlive it.
Windows 11 has a third, the I/O ring: a program lists its reads and writes in a queue, and
one call hands over the whole list. Here a read is a `co_await`, and the thread that waits
for the disk waits for the sockets, too.

For a file in Windows' cache this holds in part: a read that the cache cannot answer may
still hold the thread for a while. Opened with `{.direct = true}`, a file goes past the
cache, and its reads leave the thread free.

**Do you need it?**

- **Not for speed alone.** Against overlapped calls on a completion port, it saved 2% to 8%
  with 32 transfers under way, and cost 3% with one ([README](README.md#benchmarks)).
- **Not for a file that is in Windows' cache,** as most small ones are after the first
  read. There a plain `ReadFile` of 4 KiB took 2.3 µs in a try on a busy machine, less than
  the 3.8 µs of a read through the ring. The ring pays when the disk has to be asked, for
  then your thread goes on.
- **Not to read a configuration file** at the start. `std::ifstream` does that.
- **Not on Windows 10,** nor on the first Windows 11: writing through a ring came with
  version 22H2. [Asio](https://think-async.com/Asio/) reads and writes files on older ones,
  creates them, and also builds with Visual Studio.
- **It works in blocks,** of 512 bytes or more, on a file that exists and keeps its size. It
  is made for the file of a database, a cache or a disk image, and not for a log that
  grows.

You need Clang 20 on Linux, in WSL for example, as [`iocp`'s guide](../iocp/USAGE.md) says.
If you know Linux' io_uring, this is the same idea, but for files alone: the sockets stay
on the completion port.

## A first program

<!-- example: examples/ioring_first.cpp -->
```cpp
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
```

<!-- output: examples/ioring_first.out -->
```text
page 77 is damaged
256 pages checked, in 16 calls to Windows
```

- **The `ring` belongs to a `port`,** and `loop` waits on that port, for files and sockets
  alike. If `port`, `loop`, `spawn` and `drain` are new to you,
  [`iocp`'s guide](../iocp/USAGE.md) introduces them.
- **A read takes a buffer and gives it back,** in `got.buffer`, with the bytes in it. You
  cannot free a buffer that Windows still writes into, not even by ending the coroutine.
- **Positions and lengths are in blocks,** and `block_size` says how long one is. If the
  file ends within a block, that last part cannot be reached.
- **What a program expects comes as a value,** in the `status`: `canceled`, or
  `no_buffer_space` when more transfers are under way than the ring has places: 256, or what
  you say in `ring(port, {.entries = 1024})`. A disk that fails throws a `vtr::failure`.
- **A pool without memory gives an empty buffer,** and a read into that throws `invalid
  argument`. Look at the buffer first if the difference matters to you.
- **A token may be the last argument,** as for `iocp`'s sockets, to give up a read. A disk
  usually answers all the same.

Link `vtr::ioring`, `vtr::executor` and `vtr::pools`.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Save so that a power cut does no harm

A write is done when Windows has the bytes. They may still be in its memory, or in the
disk's. A power cut then takes them, or half of them.

<!-- example: examples/ioring_save.cpp#save -->
```cpp
// One save or load at a time.
struct save_file {
  ioring::block_file file;
  vtr::paged_buffer_pool<> buffers{page_size};
  std::optional<std::uint64_t> newest_number{}; // in the file, once `load` has looked

  // True once the state is on the disk. The state before it stays in the other page.
  vtr::task<bool> save(saved state) {
    if (!newest_number) // or a program that starts again would count from 1 again
      (void)co_await load();
    state.number = *newest_number + 1;
    state.sum = state.right_sum();
    vtr::lease page = buffers.try_acquire();
    if (!page)
      co_return false;
    const auto bytes = page.append(page_size);
    std::memset(bytes.data(), 0, bytes.size());
    std::memcpy(bytes.data(), &state, sizeof state);
    const auto done = co_await file.write_blocks(state.number % 2, std::move(page), {},
                                                 vtr::io::block_write::fua);
    if (!done.status)
      co_return false; // the next save goes to the same page
    newest_number = state.number;
    co_return true;
  }

  // The newest state that is whole. A page that the disk cannot read counts as not whole.
  vtr::task<std::optional<saved>> load() {
    std::optional<saved> newest;
    for (std::uint64_t at = 0; at < 2; ++at) {
      try {
        const auto got = co_await file.read_blocks(at, 1, buffers.try_acquire());
        if (!got.status)
          continue;
        saved state;
        std::memcpy(&state, got.buffer.bytes().data(), sizeof state);
        const bool whole = state.sum == state.right_sum();
        if (whole && (!newest || state.number > newest->number))
          newest = state;
      } catch (const vtr::failure& e) {
        std::printf("page %d: %s\n", static_cast<int>(at), e.what());
      }
    }
    newest_number = newest ? newest->number : 0;
    co_return newest;
  }
};
```

<!-- output: examples/ioring_save.out -->
```text
saved: yes, yes
we are at the dragon's cave
after half a save, we are at the dragon's cave
the next day, we are at the castle
```

- **`block_write::fua` waits until the disk says that it has the bytes** for good. That
  takes milliseconds, during which the thread serves others. A disk may say so too early,
  and no program can tell. The `{}` before it is the place of a token. For a file in
  Windows' cache it flushes the whole file.
- **The number goes on from the file's,** also in a program that starts again. If it began
  at 1 again, `save` would say yes and `load` would bring the older state.
- **One save at a time, from one program.** Two at once would take the same number and the
  same page. Nothing locks the file: a second copy of your program can open it, too.
- **It does not make a write whole.** A power cut may still leave half a page. That is why
  the old state stays in the other page, and why each has a sum. The sum in this program is
  a simple one; take a CRC-32 for data that matters.
- **After a write that threw,** the page holds the old bytes, the new ones or some of each.
  Here the other page is still good.

The program writes the half page itself. We have not cut the power on a real machine.

For many pages, one flush at the end takes the place of a wait for each:

<!-- example: examples/ioring_batch.cpp#batch -->
```cpp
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
```

<!-- output: examples/ioring_batch.out -->
```text
on the disk, with 1 flush(es)
```

**Wait for the writes before you flush.** `flush` answers for those that have ended when it
is called, and for no other. `vtr::when_all` waits for all four, and throws when one of them
threw. If `flush` itself throws, do not count on any write since the last one that
succeeded.

## Know what it costs

<!-- example: examples/ioring_cost.cpp#read -->
```cpp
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
```

<!-- output: examples/ioring_cost.out -->
```text
 1 at a time: 256 pages in 256 calls
 8 at a time: 256 pages in  32 calls
32 at a time: 256 pages in   8 calls
a reader's frame: 336 bytes, once
the file object:  56 bytes
```

- **How many calls?** Each call takes along what was asked since the call before. This is
  the best case: the file was in Windows' cache, so all reads came back together, and the
  next ones went out together. A disk hands them back one by one, and then nearly each has
  a call of its own: 222 to 225 for the last row, when we read the same file with
  `{.direct = true}`.
- **Where does it allocate?** In the ring, a table for the transfers under way, which grows
  with them and shrinks again. A read or a write has no coroutine of its own.
- **How large is the coroutine?** 336 bytes for this reader, once, and not for each page.
- **Is error handling simple?** One `catch` for each coroutine that you spawn. The buffer is
  back in its pool by then, and the file can still be used.

[`ioring_copy.cpp`](examples/ioring_copy.cpp) copies a file without an executor, with
nothing but the port.

## When it goes wrong

- **`unsupported` when the ring is made:** this Windows has no ring that writes files.
- **`I/O failure` from `open`:** the file does not exist, another program has it for itself,
  it is a directory, or you may not write to it. For a read-only file give
  `{.read_only = true}`. The library does not say which it was; `std::filesystem::status`
  tells the first and the third.
- **`invalid argument` from `open`:** the block size is no power of two from 512 up, the
  file is smaller than one block, or, with `direct`, the disk's sectors are larger than
  your blocks.
- **`invalid argument` from a read or a write:** it goes past the end of the file, the
  buffer is empty or too small, or, with `direct`, the buffer does not start where a sector
  could. For a write, the bytes must fill whole blocks.
- **Sockets wait after all, now and then.** Bytes to and from Windows' cache are copied on
  your thread, and a read that the cache cannot answer may hold it longer. So does a write
  to a part of the file that was never written, for Windows first writes zeros up to there.
  Fill a new file from its start to its end; setting its size is not enough.
- **A `direct` read takes longer while the file is flushed,** about 2.5 ms on our machine.
  Only that coroutine waits.
- **The program does not end.** A ring's destructor waits until the last transfer has ended,
  however long the disk takes. Let the tasks that use the file end first, with `drain`, and
  then destroy the file, the ring and the port in that order, as here.

## Testing your program

Write the part that reads and writes as a template over `io::block_device`, and a test can
give it a device in memory, `vtr::block`'s
[`memory_device`](../../../libraries/storage/block/README.md#fault-injection), which can
fail a transfer or lose what was not flushed. Such a test runs on Linux, too.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to try on files that exist. Its tests ran on one Windows 11 machine. What a
finished one would have first is a way to make a file and to let it grow.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `checker all{ioring::block_file::open(ring, reinterpret_cast<const char*>(name.c_str()),`
  breaks 1: a file's name takes a conversion and a cast. Wanted:
  `ioring::block_file::open(ring, path, {.block_size = page_size});`.
- `} catch (const vtr::failure& e) { // no such file, or a Windows without I/O rings`
  breaks 2: a file that is missing and one that another program holds are both
  `I/O failure`. Wanted: `e.is(vtr::io::error::not_found)`, and a code of its own for each
  of the others.
- "Creating, growing and naming files" breaks 4: a program needs a second library to make
  the file. Wanted: `ioring::block_file::create(ring, path, {.blocks = 256});`.
- "It is a block device over an existing file" breaks 3: a log or a text has no blocks.
  Wanted: `co_await file.read_at(offset, std::move(buffer));`.
