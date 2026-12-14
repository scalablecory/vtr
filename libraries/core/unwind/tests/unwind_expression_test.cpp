// DWARF expressions as CFI uses them (DWARF 5, section 2.5.1): every operation taken,
// the stack and step bounds, and the refused forms.
#include <cstdint>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/expression.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::unwind;
using vtr::unwind::testing::bytes;
using vtr::unwind::testing::no_error;

namespace {

using word = std::uint64_t;

// Evaluates `ops` (an expression block) against `regs` and a stack image at 0x7000.
std::expected<word, error> eval(const bytes& ops, const registers<x86_64>& regs = {},
                                std::optional<word> initial = std::nullopt) {
  bytes b;
  b.block(ops);
  vtr::unwind::testing::stack_image<word> stack(0x7000, 4);
  stack.store(0x7008, 0x1122334455667788ULL);
  const section<word> sec{std::span<const std::byte>(b.data()), 0x100};
  return evaluate<x86_64>(sec, 0, regs, stack.memory(), initial);
}

} // namespace

TEST_CASE("expression: literals and constants of every width") {
  CHECK_EQ(*eval(bytes{0x30}), 0U);
  CHECK_EQ(*eval(bytes{0x4f}), 31U);
  CHECK_EQ(*eval(bytes().u8(0x03).u64(0xdeadbeefcafeULL)), 0xdeadbeefcafeULL);
  CHECK_EQ(*eval(bytes{0x08, 0xff}), 0xffU);
  CHECK_EQ(*eval(bytes{0x09, 0xff}), ~word{0});
  CHECK_EQ(*eval(bytes().u8(0x0a).u16(0xfffe)), 0xfffeU);
  CHECK_EQ(*eval(bytes().u8(0x0b).u16(0xfffe)), static_cast<word>(-2));
  CHECK_EQ(*eval(bytes().u8(0x0c).u32(0xfffffffeU)), 0xfffffffeU);
  CHECK_EQ(*eval(bytes().u8(0x0d).u32(0xfffffffeU)), static_cast<word>(-2));
  CHECK_EQ(*eval(bytes().u8(0x0e).u64(7)), 7U);
  CHECK_EQ(*eval(bytes().u8(0x0f).u64(~std::uint64_t{0})), ~word{0});
  CHECK_EQ(*eval(bytes().u8(0x10).uleb(1000)), 1000U);
  CHECK_EQ(*eval(bytes().u8(0x11).sleb(-1000)), static_cast<word>(-1000));
}

TEST_CASE("expression: stack operations") {
  CHECK_EQ(*eval(bytes{0x31, 0x12, 0x22}), 2U);          // dup, plus
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x13}), 1U);          // drop
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x14}), 1U);          // over
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x33, 0x15, 2}), 1U); // pick 2
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x16}), 1U);          // swap
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x16, 0x13}), 2U);
  // rot: 1 2 3 -> 3 1 2 (the top moves to third)
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x33, 0x17}), 2U);
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x33, 0x17, 0x13}), 1U);
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x33, 0x17, 0x13, 0x13}), 3U);
  CHECK(eval(bytes{0x31, 0x15, 1}).error_or(no_error) == error::malformed); // pick past the bottom
  CHECK(eval(bytes{0x12}).error_or(no_error) == error::malformed);
  CHECK(eval(bytes{0x31, 0x16}).error_or(no_error) == error::malformed);
  CHECK(eval(bytes{0x31, 0x32, 0x17}).error_or(no_error) == error::malformed);
  CHECK(eval(bytes{0x31, 0x13}).error_or(no_error) == error::malformed); // empty at the end
  CHECK(eval(bytes{}).error_or(no_error) == error::malformed);
}

TEST_CASE("expression: arithmetic and logic wrap at the word") {
  CHECK_EQ(*eval(bytes{0x3c, 0x3a, 0x1a}), 8U);                          // and
  CHECK_EQ(*eval(bytes{0x3c, 0x3a, 0x21}), 14U);                         // or
  CHECK_EQ(*eval(bytes{0x3c, 0x3a, 0x27}), 6U);                          // xor
  CHECK_EQ(*eval(bytes{0x33, 0x35, 0x1c}), static_cast<word>(-2));       // minus
  CHECK_EQ(*eval(bytes{0x33, 0x35, 0x1e}), 15U);                         // mul
  CHECK_EQ(*eval(bytes{0x37, 0x33, 0x1d}), 1U);                          // mod
  CHECK_EQ(*eval(bytes{0x09, 0xf9, 0x32, 0x1b}), static_cast<word>(-3)); // div -7/2
  CHECK_EQ(*eval(bytes{0x09, 0xf9, 0x19}), 7U);                          // abs
  CHECK_EQ(*eval(bytes{0x35, 0x1f}), static_cast<word>(-5));             // neg
  CHECK_EQ(*eval(bytes{0x30, 0x20}), ~word{0});                          // not
  CHECK_EQ(*eval(bytes{0x35, 0x23, 0x80, 0x01}), 133U);                  // plus_uconst
  CHECK_EQ(*eval(bytes{0x31, 0x34, 0x24}), 16U);                         // shl
  CHECK_EQ(*eval(bytes{0x31, 0x08, 64, 0x24}), 0U);                      // shl past the word
  CHECK_EQ(*eval(bytes{0x40, 0x32, 0x25}), 4U);                          // shr
  CHECK_EQ(*eval(bytes{0x09, 0xf0, 0x32, 0x26}), static_cast<word>(-4)); // shra
  CHECK_EQ(*eval(bytes{0x09, 0xf0, 0x08, 64, 0x26}), ~word{0});
  CHECK_EQ(*eval(bytes{0x31, 0x08, 64, 0x26}), 0U);
  // div of the minimum by -1 does not trap
  CHECK_EQ(*eval(bytes().u8(0x0e).u64(0x8000000000000000ULL).u8(0x09).u8(0xff).u8(0x1b)),
           0x8000000000000000ULL);
  CHECK(eval(bytes{0x31, 0x30, 0x1b}).error_or(no_error) == error::malformed);
  CHECK(eval(bytes{0x31, 0x30, 0x1d}).error_or(no_error) == error::malformed);
  CHECK(eval(bytes{0x31, 0x22}).error_or(no_error) == error::malformed);
}

TEST_CASE("expression: comparisons are signed") {
  CHECK_EQ(*eval(bytes{0x09, 0xff, 0x31, 0x2d}), 1U); // -1 < 1
  CHECK_EQ(*eval(bytes{0x09, 0xff, 0x31, 0x2b}), 0U); // -1 > 1
  CHECK_EQ(*eval(bytes{0x31, 0x31, 0x2a}), 1U);       // ge
  CHECK_EQ(*eval(bytes{0x31, 0x32, 0x2c}), 1U);       // le
  CHECK_EQ(*eval(bytes{0x31, 0x31, 0x29}), 1U);       // eq
  CHECK_EQ(*eval(bytes{0x31, 0x31, 0x2e}), 0U);       // ne
}

TEST_CASE("expression: branches, skips and their bounds") {
  // lit1; bra +1; lit5; lit7 -> 7 (the branch skips lit5)
  CHECK_EQ(*eval(bytes().u8(0x31).u8(0x28).u16(1).u8(0x35).u8(0x37)), 7U);
  // lit0; bra +1; lit5 -> 5 (not taken)
  CHECK_EQ(*eval(bytes().u8(0x30).u8(0x28).u16(1).u8(0x35)), 5U);
  // skip +1 over lit5; lit7
  CHECK_EQ(*eval(bytes().u8(0x2f).u16(1).u8(0x35).u8(0x37)), 7U);
  // a skip to its own start loops until the step bound
  CHECK(eval(bytes().u8(0x31).u8(0x2f).u16(0xfffd)).error_or(no_error) == error::limit);
  CHECK(eval(bytes().u8(0x2f).u16(100)).error_or(no_error) == error::malformed);
  CHECK(eval(bytes().u8(0x2f).u16(0xff00)).error_or(no_error) == error::malformed);
  CHECK(eval(bytes().u8(0x28).u16(0)).error_or(no_error) == error::malformed); // bra on nothing
}

TEST_CASE("expression: a countdown loop runs to the step bound, not past it") {
  // const2u N; L: lit1; minus; dup; bra L  -- four operations per iteration
  const auto countdown = [](std::uint16_t n) {
    return eval(bytes().u8(0x0a).u16(n).u8(0x31).u8(0x1c).u8(0x12).u8(0x28).u16(0xfffa));
  };
  CHECK_EQ(*countdown(200), 0U);                            // 801 operations
  CHECK(countdown(300).error_or(no_error) == error::limit); // 1201 operations
  static_assert(4 * 200 + 1 < expression_steps && 4 * 300 + 1 > expression_steps);
}

TEST_CASE("expression: the stack bound") {
  bytes deep;
  for (std::size_t i = 0; i < 32; ++i) { // expression_stack, as a literal
    deep.u8(0x31);
  }
  CHECK_EQ(*eval(deep), 1U);
  deep.u8(0x31);
  CHECK(eval(deep).error_or(no_error) == error::limit);
  // A loop that pushes overflows the stack before the step bound.
  CHECK(eval(bytes().u8(0x31).u8(0x2f).u16(0xfffc)).error_or(no_error) == error::limit);
}

TEST_CASE("expression: registers, loads and the initial value") {
  registers<x86_64> regs;
  regs.value[7] = 0x7000;                                             // rsp
  regs.value[6] = 0x1000;                                             // rbp
  CHECK_EQ(*eval(bytes().u8(0x77).sleb(8), regs), 0x7008U);           // breg7 +8
  CHECK_EQ(*eval(bytes().u8(0x92).uleb(6).sleb(-16), regs), 0x0ff0U); // bregx 6 -16
  CHECK_EQ(*eval(bytes().u8(0x77).sleb(8).u8(0x06), regs), 0x1122334455667788ULL);
  CHECK_EQ(*eval(bytes().u8(0x77).sleb(8).u8(0x94).u8(2), regs), 0x7788U);
  CHECK_EQ(*eval(bytes{0x23, 8}, regs, word{0x7000}), 0x7008U); // initial pushed
  CHECK(eval(bytes().u8(0x77).sleb(64).u8(0x06), regs).error_or(no_error) == error::memory);
  CHECK(eval(bytes().u8(0x77).sleb(8).u8(0x94).u8(9), regs).error_or(no_error) == error::malformed);
  CHECK(eval(bytes().u8(0x77).sleb(8).u8(0x94).u8(0), regs).error_or(no_error) == error::malformed);
  CHECK(eval(bytes().u8(0x92).uleb(40).sleb(0), regs).error_or(no_error) == error::bad_register);
  CHECK(eval(bytes().u8(0x8f).sleb(0), regs).error_or(no_error) == error::bad_register); // breg31
}

TEST_CASE("expression: operations CFI may not use are refused") {
  CHECK(eval(bytes{0x50}).error_or(no_error) == error::unsupported); // reg0
  CHECK(eval(bytes{0x9c}).error_or(no_error) == error::unsupported); // call_frame_cfa
  CHECK(eval(bytes{0xe0}).error_or(no_error) == error::unsupported); // GNU push_tls_address
  CHECK_EQ(*eval(bytes{0x31, 0x96}), 1U);                            // nop
}

TEST_CASE("expression: a block past its section and a cut operand") {
  bytes b;
  b.uleb(10).u8(0x31);
  const section<word> sec{std::span<const std::byte>(b.data()), 0};
  CHECK(evaluate<x86_64>(sec, 0, registers<x86_64>{}, bounded_memory<word>{}, std::nullopt)
            .error_or(no_error) == error::truncated);
  CHECK(eval(bytes{0x0c, 1, 2}).error_or(no_error) == error::truncated);
}
