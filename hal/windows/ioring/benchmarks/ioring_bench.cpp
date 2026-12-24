// One 4 KiB block of a 16 MiB file, through block_file and through plain overlapped calls on
// a completion port of their own, at one and at 32 blocks under way. The blocks come in a
// scattered order. Unbuffered, the disk is part of the number; cached, it is not.
#include "../tests/ioring_scratch_file.hpp"

#include <array>
#include <utility>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/ioring/block.hpp>
#include <vtr/pools/buffer_pool.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

using namespace vtr;

namespace {
constexpr std::uint32_t block = 4096;
constexpr std::uint64_t blocks = 4096;
constexpr std::uint32_t most = 32; // under way at once
alignas(block) std::byte memory[buffer_pool::memory_required(block, most)];

void require(bool ok) {
  if (!ok)
    __builtin_trap();
}
std::uint64_t scattered(std::uint64_t i) { return i * 1657 % blocks; }

// The one file, made before main() so that no benchmark pays for it. The write at its end
// makes Windows write the rest too: it does not go to the disk for a part never written.
// The pause: for about a second after a file was made, unbuffered reads of it are served one
// at a time, whatever asks for them (README, "Benchmarks").
struct written_file : ioring::testing::scratch_file {
  written_file() : scratch_file(blocks * block) {
    put(blocks * block - 1, "x");
    ::Sleep(3000);
  }
};
const written_file file_used;

enum class way { read, write };

// One of the tasks that share `left`: a block, then the next.
task<void> transfer(ioring::block_file& f, buffer_pool& pool, way what, std::uint64_t* left,
                    std::uint32_t* running) {
  while (*left > 0) {
    const std::uint64_t at = scattered(--*left);
    lease buffer = pool.try_acquire();
    if (what == way::read) {
      auto got = co_await f.read_blocks(at, 1, std::move(buffer));
      require(got.status.has_value());
    } else {
      buffer.append(block);
      auto put = co_await f.write_blocks(at, std::move(buffer));
      require(put.status.has_value());
    }
  }
  --*running;
}

enum class buffers { ordinary, registered };

void through_ring(std::uint64_t n, way what, bool direct, std::uint32_t depth,
                  buffers how = buffers::ordinary) {
  iocp::port port;
  ioring::ring ring(port);
  if (how == buffers::registered) {
    ring.register_memory(memory);
    while (ring.registered_bytes() == 0) {
      require(ring.stats().refusals == 0);
      port.poll();
    }
  }
  auto f =
      ioring::block_file::open(ring, file_used.path(), {.block_size = block, .direct = direct});
  buffer_pool pool{memory, block, most};
  std::uint32_t running = depth;
  for (std::uint32_t i = 0; i < depth; ++i)
    start_detached(transfer(f, pool, what, &n, &running));
  while (running != 0)
    port.wait(time::instant::max());
  require((ring.stats().registered != 0) == (how == buffers::registered));
}

void through_port(std::uint64_t n, way what, bool direct, std::uint32_t depth) {
  const HANDLE file =
      ::CreateFileA(file_used.path(), GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED | (direct ? FILE_FLAG_NO_BUFFERING : 0), nullptr);
  const HANDLE port = ::CreateIoCompletionPort(file, nullptr, 0, 1);
  require(file != INVALID_HANDLE_VALUE && port != nullptr);
  std::array<OVERLAPPED, most> slots{};
  const auto start = [&](std::uint32_t slot) {
    const std::uint64_t at = scattered(--n) * block;
    slots[slot] = {};
    slots[slot].Offset = static_cast<DWORD>(at);
    slots[slot].OffsetHigh = static_cast<DWORD>(at >> 32);
    std::byte* buffer = memory + std::size_t{slot} * block;
    const BOOL done = what == way::read ? ::ReadFile(file, buffer, block, nullptr, &slots[slot])
                                        : ::WriteFile(file, buffer, block, nullptr, &slots[slot]);
    require(done != 0 || ::GetLastError() == ERROR_IO_PENDING);
  };
  std::uint32_t running = 0;
  for (; running < depth && n > 0; ++running)
    start(running);
  while (running != 0) {
    std::array<OVERLAPPED_ENTRY, 64> ended{};
    ULONG count = 0;
    require(::GetQueuedCompletionStatusEx(port, ended.data(), 64, &count, INFINITE, FALSE) != 0);
    for (ULONG i = 0; i < count; ++i) {
      require(ended[i].dwNumberOfBytesTransferred == block);
      if (n > 0)
        start(static_cast<std::uint32_t>(ended[i].lpOverlapped - slots.data()));
      else
        --running;
    }
  }
  ::CloseHandle(port);
  ::CloseHandle(file);
}
} // namespace

BENCHMARK("ioring: unbuffered 4 KiB read, 1 under way", n) { through_ring(n, way::read, true, 1); }
BENCHMARK("the same on a completion port, no awaiter: unbuffered 4 KiB read, 1 under way", n) {
  through_port(n, way::read, true, 1);
}
BENCHMARK("ioring: unbuffered 4 KiB read, 32 under way", n) {
  through_ring(n, way::read, true, 32);
}
BENCHMARK("ioring, registered buffers: unbuffered 4 KiB read, 32 under way", n) {
  through_ring(n, way::read, true, 32, buffers::registered);
}
BENCHMARK("the same on a completion port, no awaiter: unbuffered 4 KiB read, 32 under way", n) {
  through_port(n, way::read, true, 32);
}
BENCHMARK("ioring: unbuffered 4 KiB write, 32 under way", n) {
  through_ring(n, way::write, true, 32);
}
BENCHMARK("ioring, registered buffers: unbuffered 4 KiB write, 32 under way", n) {
  through_ring(n, way::write, true, 32, buffers::registered);
}
BENCHMARK("the same on a completion port, no awaiter: unbuffered 4 KiB write, 32 under way", n) {
  through_port(n, way::write, true, 32);
}
// Last, since the next unbuffered write to a block pays for taking it out of the cache.
BENCHMARK("ioring: cached 4 KiB read, 32 under way", n) { through_ring(n, way::read, false, 32); }
BENCHMARK("ioring, registered buffers: cached 4 KiB read, 32 under way", n) {
  through_ring(n, way::read, false, 32, buffers::registered);
}
BENCHMARK("the same on a completion port, no awaiter: cached 4 KiB read, 32 under way", n) {
  through_port(n, way::read, false, 32);
}

VTR_BENCH_MAIN
