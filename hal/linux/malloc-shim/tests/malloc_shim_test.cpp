// The C allocation functions as the shim defines them, called as any C program does: this
// binary links the shim, so its own malloc and the C library's inner ones are the heap's.
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <pthread.h>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/malloc_shim/malloc_shim.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

extern "C" void* __libc_malloc(std::size_t bytes);
extern "C" void free_sized(void* block, std::size_t bytes) noexcept;
extern "C" void free_aligned_sized(void* block, std::size_t align, std::size_t bytes) noexcept;

using vtr::malloc_shim::owns;
using vtr::malloc_shim::stats;

namespace {

// Hidden from the compiler, which knows what malloc does and drops or refuses odd calls.
template <class T>
T opaque(T value) {
  asm volatile("" : "+r"(value));
  return value;
}
void* c_malloc(std::size_t bytes) { return opaque(std::malloc(opaque(bytes))); }
bool aligned(const void* block, std::size_t to) {
  return reinterpret_cast<std::uintptr_t>(block) % to == 0;
}

} // namespace

TEST_CASE("malloc shim: malloc, new and the C library's own allocations are the heap's") {
  void* const block = c_malloc(100);
  int* const made = opaque(new int(3));
  char* const copy = opaque(::strdup("made inside the C library"));
  CHECK(owns(block));
  CHECK(owns(made));
  CHECK(owns(copy));
  CHECK(!owns(&errno));
  CHECK(!owns(nullptr));
  std::free(block);
  delete made;
  std::free(copy);
}

TEST_CASE("malloc shim: a thread whose first allocation is inside the C library has one heap") {
  std::free(c_malloc(1)); // this thread's own
  const std::size_t before = stats().heaps;
  // Registering a thread_local destructor is the C library's allocation; the heap registers
  // one itself at a thread's first call, so it is called back in the middle of that call.
  static std::atomic<int> gone{0};
  struct leaving {
    ~leaving() { ++gone; }
  };
  for (int i = 0; i < 20; ++i)
    std::thread([] {
      static thread_local leaving first;
      (void)opaque(&first);
      std::free(opaque(::strdup("x")));
    }).join();
  CHECK_EQ(gone.load(), 20);
  CHECK_EQ(stats().heaps, before + 1); // each thread took over the last one's
}

TEST_CASE("malloc shim: sizes, alignments and errno are the C library's") {
  errno = 0;
  CHECK(c_malloc(SIZE_MAX) == nullptr);
  CHECK_EQ(errno, ENOMEM);
  errno = 0;
  CHECK(c_malloc(std::size_t{PTRDIFF_MAX} + 1) == nullptr);
  CHECK_EQ(errno, ENOMEM);
  void* const none = c_malloc(0);
  CHECK(none != nullptr);
  std::free(none);
  for (std::size_t bytes = 1; bytes < 300'000; bytes += 1 + bytes / 3) {
    void* const block = c_malloc(bytes);
    REQUIRE(block != nullptr);
    CHECK(aligned(block, alignof(std::max_align_t)));
    CHECK(malloc_usable_size(block) >= bytes);
    std::memset(block, 0xff, malloc_usable_size(block));
    errno = 7;
    std::free(block);
    CHECK_EQ(errno, 7);
  }
  CHECK_EQ(malloc_usable_size(nullptr), 0u);
}

TEST_CASE("malloc shim: malloc and realloc end a program that the kernel gives no memory") {
  constexpr std::size_t more = std::size_t{1} << 48; // than a process has addresses
  CHECK(vtr::testing::panics_saying("out of memory: general heap, 281474976710656 bytes",
                                    [] { (void)c_malloc(more); }));
  void* const block = c_malloc(100);
  CHECK(vtr::testing::panics_saying("out of memory: general heap, 281474976710656 bytes",
                                    [&] { (void)opaque(std::realloc(block, opaque(more))); }));
  std::free(block);
}

TEST_CASE("malloc shim: a free that calls the kernel leaves errno alone") {
  // Beyond what the cache keeps, each goes back with an munmap.
  void* blocks[40];
  for (void*& block : blocks)
    block = c_malloc(5u << 20);
  errno = 7;
  for (void* const block : blocks)
    std::free(block);
  CHECK_EQ(errno, 7);
  std::free(nullptr);
  CHECK_EQ(errno, 7);
}

TEST_CASE("malloc shim: calloc and reallocarray clear, and refuse a product that overflows") {
  for (const std::size_t bytes : {std::size_t{64}, std::size_t{5000}, std::size_t{3} << 20}) {
    void* const dirty = c_malloc(bytes);
    std::memset(dirty, 0xff, bytes);
    std::free(dirty); // the next of its size
    auto* const clear = static_cast<unsigned char*>(opaque(std::calloc(bytes / 8, 8)));
    REQUIRE(clear != nullptr);
    std::size_t set = 0;
    for (std::size_t i = 0; i < bytes; ++i)
      set += clear[i] != 0;
    CHECK_EQ(set, 0u);
    std::free(clear);
  }
  errno = 0;
  constexpr std::size_t quarter = SIZE_MAX / 4 + 2; // four of them are 4 bytes, wrapped
  CHECK(opaque(std::calloc(opaque(quarter), 4)) == nullptr);
  CHECK_EQ(errno, ENOMEM);
  void* const kept = c_malloc(16);
  errno = 0;
  CHECK(opaque(::reallocarray(opaque(kept), opaque(quarter), 4)) == nullptr);
  CHECK_EQ(errno, ENOMEM);
  void* const grown = opaque(::reallocarray(kept, 100, 10)); // still ours to give
  CHECK(malloc_usable_size(grown) >= 1000);
  std::free(grown);
}

TEST_CASE("malloc shim: realloc grows, shrinks, frees at 0 and keeps the block when refused") {
  char* text = static_cast<char*>(opaque(std::realloc(nullptr, 6)));
  std::strcpy(text, "hello");
  for (const std::size_t bytes : {std::size_t{100}, std::size_t{9} << 20, std::size_t{6}}) {
    text = static_cast<char*>(opaque(std::realloc(text, bytes)));
    REQUIRE(text != nullptr);
    CHECK(std::strcmp(text, "hello") == 0);
  }
  errno = 0;
  CHECK(opaque(std::realloc(opaque(text), opaque(SIZE_MAX / 2))) == nullptr);
  CHECK_EQ(errno, ENOMEM);
  CHECK(std::strcmp(text, "hello") == 0);
  const std::size_t large = stats().store.large_blocks;
  void* const block = c_malloc(9u << 20);
  CHECK_EQ(stats().store.large_blocks, large + 1);
  CHECK(opaque(std::realloc(block, opaque(std::size_t{0}))) == nullptr);
  CHECK_EQ(stats().store.large_blocks, large);
  std::free(text);
}

TEST_CASE("malloc shim: every way to ask for an alignment, and what each refuses") {
  void* block = &block;
  void* const untouched = block;
  errno = 7;
  CHECK_EQ(::posix_memalign(&block, opaque(std::size_t{0}), 8), EINVAL);
  CHECK_EQ(::posix_memalign(&block, opaque(std::size_t{4}), 8), EINVAL);
  CHECK_EQ(::posix_memalign(&block, opaque(std::size_t{24}), 8), EINVAL);
  CHECK_EQ(::posix_memalign(&block, 64, opaque(SIZE_MAX / 2)), ENOMEM);
  CHECK(block == untouched);
  CHECK_EQ(errno, 7);
  for (std::size_t align = sizeof(void*); align <= std::size_t{4} << 20; align *= 2) {
    CHECK_EQ(::posix_memalign(&block, align, 100), 0);
    CHECK(aligned(block, align));
    std::free(block);
    block = opaque(std::aligned_alloc(align, align));
    CHECK(block != nullptr);
    CHECK(aligned(block, align));
    free_aligned_sized(block, align, align);
    block = opaque(::memalign(align - 1, 100)); // counts as the next power of two
    CHECK(block != nullptr);
    CHECK(aligned(block, align));
    std::free(block);
  }
  errno = 0;
  CHECK(opaque(std::aligned_alloc(opaque(std::size_t{24}), 48)) == nullptr);
  CHECK_EQ(errno, EINVAL);
  errno = 0;
  CHECK(opaque(::memalign(opaque(SIZE_MAX), 48)) == nullptr);
  CHECK_EQ(errno, EINVAL);
  const auto page = static_cast<std::size_t>(::getpagesize());
  block = opaque(::valloc(1));
  CHECK(aligned(block, page));
  std::free(block);
  block = opaque(::pvalloc(page + 1));
  CHECK(aligned(block, page));
  CHECK(malloc_usable_size(block) >= 2 * page);
  std::free(block);
  errno = 0;
  CHECK(opaque(::pvalloc(opaque(SIZE_MAX))) == nullptr);
  CHECK_EQ(errno, ENOMEM);
}

TEST_CASE("malloc shim: a free with the size checks it, and a double free panics") {
  using vtr::testing::panics;
  void* const block = c_malloc(100);
  CHECK(panics([&] { free_sized(block, 1000); }));
  free_sized(block, 100);
  free_sized(nullptr, 100);
  CHECK(panics([&] { std::free(opaque(block)); }));
}

TEST_CASE("malloc shim: a block from the C library's own malloc goes back to it") {
  for (const std::size_t bytes : {std::size_t{100}, std::size_t{1} << 20}) { // its heap, a mapping
    auto* block = static_cast<char*>(opaque(__libc_malloc(bytes)));
    REQUIRE(block != nullptr);
    CHECK(!owns(block));
    CHECK(malloc_usable_size(block) >= bytes);
    std::strcpy(block, "from before");
    block = static_cast<char*>(opaque(std::realloc(block, 3 * bytes)));
    REQUIRE(block != nullptr);
    CHECK(std::strcmp(block, "from before") == 0);
    std::free(block);
    free_sized(__libc_malloc(bytes), bytes);
    CHECK(opaque(std::realloc(opaque(__libc_malloc(bytes)), opaque(std::size_t{0}))) == nullptr);
  }
}

TEST_CASE("malloc shim: a block of the C library's right behind one of the heap's is not its own") {
  // A block of 1200 KiB does not fill its 2 MiB, and the kernel may give the rest to anyone.
  // Here it holds a mapping made to look like one block of glibc's: a word of 0, the
  // mapping's size with bit 1 set, and the block (malloc.c, "IS_MMAPPED").
  auto* const large = static_cast<std::byte*>(c_malloc(1200 << 10));
  REQUIRE(large != nullptr);
  std::byte* const rest = large + malloc_usable_size(large);
  constexpr std::size_t bytes = 64 << 10;
  const auto map = [&] {
    return ::mmap(rest, bytes, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  };
  REQUIRE(!aligned(rest, std::size_t{2} << 20));
  REQUIRE(map() == rest);
  const std::size_t header[2] = {0, bytes | 2};
  std::memcpy(rest, header, sizeof header);
  void* const theirs = opaque(static_cast<void*>(rest + sizeof header));
  CHECK(!owns(theirs));
  CHECK(owns(rest - 1));
  CHECK_EQ(malloc_usable_size(theirs), bytes - sizeof header);
  std::free(theirs);
  REQUIRE(map() == rest); // glibc unmapped it
  ::munmap(rest, bytes);
  std::free(large);
}

namespace {

// What a child of a process with threads does with memory; ends the process.
[[noreturn]] void live_in_child(void* from_parent) {
  ::alarm(20); // a lock nobody will release ends it, not the test's time limit
  std::free(from_parent);
  std::vector<std::string> kept;
  for (std::size_t i = 0; i < 200; ++i)
    kept.emplace_back(i * 97, 'x'); // small and large, through new
  std::free(c_malloc(3u << 20));
  bool fine = false;
  std::thread([&] {
    void* const block = c_malloc(50);
    fine = kept.back().size() == 199 * 97 && block != nullptr;
    std::free(block);
  }).join();
  kept.clear();
  ::_exit(fine ? 0 : 1);
}

} // namespace

TEST_CASE("malloc shim: a child forked while other threads allocate can allocate and free") {
  std::atomic<bool> stop{false};
  std::vector<std::thread> busy;
  for (int i = 0; i < 4; ++i)
    busy.emplace_back([&] {
      while (!stop.load()) {
        std::free(c_malloc(3u << 20));                       // the store's lock
        std::thread([] { std::free(c_malloc(40)); }).join(); // the list of heaps' too
      }
    });
  int bad = 0;
  for (int i = 0; i < 200 && bad == 0; ++i) {
    void* const mine = c_malloc(500);
    const pid_t child = ::fork();
    if (child == 0)
      live_in_child(mine);
    int status = 0;
    REQUIRE(::waitpid(child, &status, 0) == child);
    bad += status != 0;
    std::free(mine);
  }
  stop = true;
  for (std::thread& one : busy)
    one.join();
  CHECK_EQ(bad, 0);
}

TEST_CASE("malloc shim: a program's own fork handlers may allocate") {
  static std::atomic<int> ran{0};
  const auto handler = [] {
    std::free(c_malloc(100));
    std::free(c_malloc(3u << 20));
    ++ran;
  };
  REQUIRE(::pthread_atfork(handler, handler, handler) == 0);
  const pid_t child = ::fork();
  if (child == 0) {
    ::alarm(20);
    ::_exit(ran.load() == 2 ? 0 : 1);
  }
  int status = 0;
  ::waitpid(child, &status, 0);
  CHECK_EQ(status, 0);
  CHECK_EQ(ran.load(), 2);
}

TEST_CASE("malloc shim: malloc_trim gives free memory back") {
  std::vector<void*> blocks;
  for (int i = 0; i < 4000; ++i)
    blocks.push_back(c_malloc(4000));
  const auto kept = [] {
    const auto now = stats().store;
    return now.held - now.returned;
  };
  const std::size_t full = kept();
  CHECK(full >= 4000u * 4000u);
  for (std::size_t i = 0; i < blocks.size(); ++i)
    if (i % 100 != 0) // several stay in every segment
      std::free(blocks[i]);
  CHECK_EQ(::malloc_trim(0), 1);
  CHECK(kept() < full / 4);
  CHECK_EQ(::malloc_trim(0), 0); // nothing more
  for (std::size_t i = 0; i < blocks.size(); i += 100)
    std::free(blocks[i]);
}
