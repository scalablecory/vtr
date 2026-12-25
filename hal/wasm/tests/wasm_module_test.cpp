// The parts of the layer that are not WebAssembly's own: the text buffer, and the product that
// the runtime computes for the compiler, against the compiler's own on this machine.
#include <cstdint>
#include <string_view>

#include <vtr/random/generator.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/wasm/detail/multiply.hpp>
#include <vtr/wasm/module.hpp>

namespace wasm = vtr::wasm;

TEST_CASE("the product of two words is the compiler's") {
  __extension__ using wide = unsigned __int128;
  const auto same = [](wasm::detail::two_words a, wasm::detail::two_words b) {
    const auto joined = [](wasm::detail::two_words v) { return wide{v.high} << 64 | v.low; };
    return joined(wasm::detail::multiply(a, b)) == joined(a) * joined(b);
  };
  constexpr std::uint64_t all = ~std::uint64_t{0};
  constexpr std::uint64_t edges[] = {0, 1, 0xffffffff, 0x100000000, 0x8000000000000000, all};
  for (const std::uint64_t low : edges)
    for (const std::uint64_t high : edges)
      for (const std::uint64_t other : edges) {
        CHECK(same({low, high}, {other, all}));
        CHECK(same({other, 1}, {low, high}));
      }
  vtr::random::generator from(vtr::random::key{1, 2});
  for (int i = 0; i < 10000; ++i)
    CHECK(same({from.next(), from.next()}, {from.next(), from.next()}));
}

TEST_CASE("text crosses in one buffer, up to all of it") {
  static wasm::text_buffer<8> shared;
  CHECK_EQ(shared.size(), 8u);
  CHECK_EQ(shared.answer("8 bytes."), 8u);
  CHECK(shared.received(8) == "8 bytes.");
  CHECK(shared.received(0).empty());
  // A part of what was sent, which lies in the buffer itself.
  CHECK_EQ(shared.answer(shared.received(8).substr(2)), 6u);
  CHECK(shared.received(6) == "bytes.");
  CHECK_EQ(shared.answer(""), 0u);
}

TEST_CASE("text that is longer than the buffer panics, sent or answered") {
  static wasm::text_buffer<8> shared;
  CHECK(vtr::testing::panics([] { (void)shared.received(9); }));
  CHECK(vtr::testing::panics([] { (void)shared.answer("9 letters"); }));
}
