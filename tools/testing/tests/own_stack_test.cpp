// own_stack finds what a call left on its stack, and only that.
#include <array>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>

#if defined(VTR_TESTING_OWN_STACK)

namespace {

using octets = std::array<std::byte, 24>;

octets pattern(unsigned start) {
  octets p{};
  for (std::size_t i = 0; i < p.size(); ++i)
    p[i] = static_cast<std::byte>(start + 7 * i);
  return p;
}

// Leaves `p` (made on this stack only) behind, or wipes it.
[[gnu::noinline]] void handle(unsigned start, bool wiped) {
  octets local;
  octets* volatile escaped = &local; // or the compiler scatters the octets
  volatile std::byte* p = escaped->data();
  for (std::size_t i = 0; i < local.size(); ++i)
    p[i] = static_cast<std::byte>(start + 7 * i);
  for (std::size_t i = 0; wiped && i < local.size(); ++i)
    p[i] = std::byte{0};
}

} // namespace

TEST_CASE("testing own_stack: finds what a call left, not what it wiped or another left") {
  auto leave = [] { handle(3, false); };
  auto wipe = [] { handle(3, true); };
  vtr::testing::own_stack left, wiped;
  CHECK(!left.holds(pattern(3)));
  left.run(leave);
  wiped.run(wipe);
  CHECK(left.holds(pattern(3)));
  CHECK(left.holds_object(pattern(3)));
  CHECK(!left.holds(pattern(4)));
  CHECK(!wiped.holds(pattern(3)));
}

#else
TEST_CASE("testing own_stack: a sanitizer build, which moves locals, does not offer it") {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || defined(__has_feature) ||     \
    !defined(__linux__)
  CHECK(true);
#else
  CHECK(false);
#endif
}
#endif
