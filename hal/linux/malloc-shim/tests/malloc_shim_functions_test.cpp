// The shim's functions under other names, beside the program's own malloc, so that the sanitizers
// can watch them: where the shim is malloc itself, there is no sanitizer. What depends on being
// malloc, the C library's own calls among it, is malloc_shim_test's.
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <malloc.h>
#include <stdlib.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/gheap/linux.hpp>
#include <vtr/malloc_shim/malloc_shim.hpp>
#include <vtr/testing/testing.hpp>

// Every header the source includes is above, so that these rename what it defines and calls and
// nothing else.
#define malloc shim_malloc
#define free shim_free
#define calloc shim_calloc
#define realloc shim_realloc
#define reallocarray shim_reallocarray
#define posix_memalign shim_posix_memalign
#define aligned_alloc shim_aligned_alloc
#define memalign shim_memalign
#define valloc shim_valloc
#define pvalloc shim_pvalloc
#define malloc_usable_size shim_malloc_usable_size
#define free_sized shim_free_sized
#define free_aligned_sized shim_free_aligned_sized
#define malloc_trim shim_malloc_trim
#include "../src/malloc_shim.cpp"

namespace {

// Writes all a caller may use, for the sanitizer to see.
void* filled(void* block) {
  REQUIRE(block != nullptr);
  std::memset(block, 0xa5, shim_malloc_usable_size(block));
  return block;
}

} // namespace

TEST_CASE("malloc shim functions: blocks of every kind are usable to their last byte") {
  for (std::size_t bytes = 1; bytes < 5'000'000; bytes += 1 + bytes / 2) {
    void* block = filled(shim_malloc(bytes));
    block = filled(shim_realloc(block, 2 * bytes));
    shim_free_sized(block, 2 * bytes);
    auto* const clear = static_cast<unsigned char*>(shim_calloc(bytes, 1));
    REQUIRE(clear != nullptr);
    CHECK(std::all_of(clear, clear + bytes, [](unsigned char one) { return one == 0; }));
    shim_free(filled(shim_reallocarray(clear, bytes, 2)));
    shim_free(filled(shim_pvalloc(bytes)));
    shim_free(filled(shim_valloc(bytes)));
  }
  for (std::size_t align = 8; align <= std::size_t{4} << 20; align *= 2) {
    void* block = nullptr;
    CHECK_EQ(shim_posix_memalign(&block, align, 100), 0);
    shim_free(filled(block));
    shim_free_aligned_sized(filled(shim_aligned_alloc(align, 100)), align, 100);
    shim_free(filled(shim_memalign(align - 1, 100)));
  }
}

TEST_CASE("malloc shim functions: arguments at the limits of their types are refused") {
  constexpr std::size_t quarter = SIZE_MAX / 4 + 2; // four of them are 4 bytes, wrapped
  void* block = nullptr;
  for (const std::size_t bytes : {SIZE_MAX, SIZE_MAX - 1, SIZE_MAX / 2, SIZE_MAX / 2 + 1}) {
    CHECK(shim_malloc(bytes) == nullptr);
    CHECK(shim_calloc(bytes, 1) == nullptr);
    CHECK(shim_realloc(nullptr, bytes) == nullptr);
    CHECK(shim_valloc(bytes) == nullptr);
    CHECK(shim_pvalloc(bytes) == nullptr);
    CHECK(shim_aligned_alloc(4096, bytes) == nullptr);
    CHECK(shim_memalign(bytes, 1) == nullptr);
    CHECK_EQ(shim_posix_memalign(&block, 4096, bytes), ENOMEM);
    CHECK_EQ(shim_posix_memalign(&block, bytes, 1), bytes == SIZE_MAX / 2 + 1 ? ENOMEM : EINVAL);
  }
  CHECK(shim_calloc(quarter, 4) == nullptr);
  CHECK(shim_reallocarray(nullptr, quarter, 4) == nullptr);
  CHECK_EQ(shim_posix_memalign(&block, 0, 1), EINVAL);
  CHECK(shim_aligned_alloc(0, 1) == nullptr);
  shim_free(filled(shim_memalign(0, 1)));
}

TEST_CASE("malloc shim functions: threads free each other's blocks and trim") {
  std::vector<void*> blocks(400);
  for (int round = 0; round < 5; ++round) {
    std::vector<std::thread> running;
    for (std::size_t one = 0; one < 4; ++one)
      running.emplace_back([&, one] {
        for (std::size_t at = one; at < blocks.size(); at += 4) {
          void*& mine = blocks[(at + static_cast<std::size_t>(round)) % blocks.size()];
          shim_free(mine); // another thread's, of the round before
          mine = filled(shim_malloc(at * 100));
        }
        shim_malloc_trim(0);
      });
    for (std::thread& one : running)
      one.join();
  }
  for (void* const block : blocks)
    shim_free(block);
}
