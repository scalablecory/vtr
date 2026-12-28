// crypto::passphrase_box when a machine has not the memory, and what it gives back to the heap:
// each allocation refused in turn, and each freed block of Argon2's looked at. It replaces
// `operator new`, so it is a program of its own.
#include "sources.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::argon2_cost;
using crypto::passphrase_box;

namespace {

constexpr argon2_cost cost{.memory_kib = 64, .passes = 1};
constexpr crypto::weak_cost weak{cost};
constexpr std::size_t large = cost.bytes();

// Every operator new of this program: how many there were, and which one fails (0: none).
std::size_t allocations = 0, fails_at = 0;
// The last allocation of Argon2's size, while it lives, and what was freed of that size: how many,
// and how many bytes in them were not zero.
void* large_one = nullptr;
// How many bytes of it lie in front of the vector's: Microsoft's std::allocator asks for up to 64
// more for a large piece, and lets its own begin at a multiple of 32, behind an address of its own.
std::size_t in_front = 0;
std::size_t freed = 0, left_behind = 0;

void give_back(void* at) noexcept {
  if (at != nullptr && at == large_one) {
    const std::span<const std::byte> all(static_cast<const std::byte*>(at) + in_front, large);
    ++freed;
    left_behind += static_cast<std::size_t>(
        std::ranges::count_if(all, [](std::byte b) { return b != std::byte{}; }));
    large_one = nullptr;
  }
  std::free(at);
}

} // namespace

void* operator new(std::size_t size) {
  if (++allocations == fails_at)
    throw std::bad_alloc();
  void* const made = std::malloc(size);
  if (made == nullptr)
    throw std::bad_alloc();
  if (size >= large && size <= large + 64) {
    large_one = made;
    const auto place = reinterpret_cast<std::uintptr_t>(made);
    in_front = size == large ? 0 : ((place + (size - large)) & ~std::uintptr_t{31}) - place;
  }
  return made;
}
void operator delete(void* at) noexcept { give_back(at); }
void operator delete(void* at, std::size_t) noexcept { give_back(at); }

namespace {

constexpr std::string_view words = "correct horse battery staple";

// Runs `f` with its allocation number `n` refused (0: none), and says whether bad_alloc came out.
template <class F>
bool out_of_memory(std::size_t n, F&& f) {
  allocations = 0;
  fails_at = n;
  bool threw = false;
  try {
    f();
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  fails_at = 0;
  return threw;
}

} // namespace

TEST_CASE("passphrase-memory: a machine without the memory gets bad_alloc and no weaker key") {
  auto chance = counting_source();
  const auto make = [&] { (void)passphrase_box::make(words, weak, chance); };
  CHECK(out_of_memory(1, make));
  CHECK(chance.draws == 0);
  CHECK(!out_of_memory(2, make)); // there is one
  CHECK(chance.draws == 1);

  const auto file =
      passphrase_box::make(words, weak, chance).lock({.name = "n", .content = "We meet at 8."});
  bool opened = false;
  const auto open = [&] { opened = passphrase_box::open(words, "n", file, chance).has_value(); };
  CHECK(out_of_memory(1, open)); // the content's room
  CHECK(out_of_memory(2, open)); // Argon2's
  CHECK(!opened);
  CHECK(!out_of_memory(3, open));
  CHECK(opened);
}

TEST_CASE("passphrase-memory: what goes back to the heap is zeros, whatever came out") {
  auto chance = counting_source();
  const auto all_zeros = [&](std::size_t times) {
    const bool right = freed == times && left_behind == 0;
    freed = left_behind = 0;
    return right;
  };
  freed = left_behind = 0; // the cases before this one
  {
    std::vector<std::byte> seen(large, std::byte{1});
  }
  CHECK(freed == 1);
  CHECK(left_behind == large);
  freed = left_behind = 0;

  auto file =
      passphrase_box::make(words, weak, chance).lock({.name = "n", .content = "We meet at 8."});
  CHECK(all_zeros(1));
  CHECK(passphrase_box::open(words, "n", file, chance).has_value());
  CHECK(all_zeros(1));
  CHECK(!passphrase_box::open("other words", "n", file, chance));
  CHECK(all_zeros(1));
  file.back() ^= std::byte{1};
  CHECK(!passphrase_box::open(words, "n", file, chance));
  CHECK(all_zeros(1));
  chance.good = chance.draws;
  bool threw = false;
  try {
    (void)passphrase_box::make(words, weak, chance);
  } catch (const io_failure&) {
    threw = true;
  }
  CHECK(threw);
  CHECK(all_zeros(1));
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("passphrase-memory: a refused allocation leaves no words on the stack") {
  auto chance = counting_source();
  const auto file =
      passphrase_box::make(words, weak, chance).lock({.name = "n", .content = "We meet at 8."});
  for (const std::size_t refused : {std::size_t{1}, std::size_t{2}}) {
    bool threw = false;
    testing::own_stack stack;
    auto work = [&] {
      threw = out_of_memory(refused, [&] { (void)passphrase_box::open(words, "n", file, chance); });
    };
    stack.run(work);
    CHECK(threw);
    CHECK(!stack.holds(crypto::bytes_of(words).first(16)));
  }
}
#endif
