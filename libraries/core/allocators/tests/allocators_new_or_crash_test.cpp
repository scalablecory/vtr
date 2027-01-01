// A program whose `new` ends it without memory (vtr/allocators/new_or_crash.hpp): each form
// of `new`, and what the standard library asks for itself.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <vector>
#include <vtr/allocators/new_or_crash.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using vtr::testing::panics_saying;

namespace {

// More than any machine's address space holds, and no length that the compiler refuses.
volatile std::size_t too_much = std::size_t{1} << 48;

struct alignas(64) line {
  std::array<std::byte, 64> bytes;
};

// Kept where the compiler cannot see that nobody uses it: it may leave a `new` out.
void* volatile kept = nullptr;

} // namespace

TEST_CASE("new or crash: a program that gets no memory ends and says how much it asked for") {
  CHECK(panics_saying("out of memory: operator new, 281474976710656 bytes",
                      [] { kept = ::operator new(too_much); }));
  CHECK(panics_saying("out of memory: operator new, 281474976710656 bytes",
                      [] { kept = new char[too_much]; }));
}

TEST_CASE("new or crash: memory with an alignment of its own ends the program too") {
  CHECK(panics_saying("out of memory: operator new, 281474976710656 bytes",
                      [] { kept = new line[too_much / sizeof(line)]; }));
  // Too large to be rounded up to its alignment.
  CHECK(panics_saying("out of memory: operator new", [] {
    kept = ::operator new(SIZE_MAX - (too_much >> 48), std::align_val_t{64});
  }));
}

TEST_CASE("new or crash: nothrow is no way round it") {
  CHECK(panics_saying("out of memory: operator new, 281474976710656 bytes",
                      [] { kept = ::operator new(too_much, std::nothrow); }));
  CHECK(panics_saying("out of memory: operator new, 281474976710656 bytes",
                      [] { kept = new (std::nothrow) char[too_much]; }));
}

TEST_CASE("new or crash: a container of the standard library ends the program, caught or not") {
  // Microsoft's allocator asks for 39 bytes more, so the last digits are left out.
  CHECK(panics_saying("out of memory: operator new, 281474976710", [] {
    std::vector<char> letters;
    try {
      letters.reserve(too_much);
      kept = letters.data();
    } catch (const std::bad_alloc&) {
      return;
    }
  }));
}

TEST_CASE("new or crash: ordinary memory comes, is aligned and goes back") {
  for (std::size_t bytes = 0; bytes < 300; ++bytes) {
    void* const made = ::operator new(bytes);
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(made) % alignof(std::max_align_t), 0u);
    std::memset(made, 0x5a, bytes);
    ::operator delete(made);
    void* const aligned = ::operator new(bytes, std::align_val_t{256});
    CHECK_EQ(reinterpret_cast<std::uintptr_t>(aligned) % 256, 0u);
    std::memset(aligned, 0x5a, bytes);
    ::operator delete(aligned, bytes, std::align_val_t{256});
  }
  const auto lines = std::make_unique<line[]>(3);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(lines.get()) % 64, 0u);
  std::vector<int> numbers(1000, 7);
  numbers.resize(5000, 8);
  CHECK_EQ(numbers[999] + numbers[4999], 15);
  delete new (std::nothrow) int(3);
}
