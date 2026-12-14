// The Arm EHABI's index search, entry decoding and frame unwinding instructions
// (ehabi.hpp; IHI 0038, sections 6 and 10.3) over hand-written tables and a stack in an
// array: every instruction class, every malformed, truncated and unsupported encoding,
// and the bounds of the index and the table.
#include <cstdint>
#include <vector>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/ehabi.hpp>
#include <vtr/unwind/ehabi_instructions.hpp>
#include <vtr/unwind/testing/builder.hpp>
#include <vtr/unwind/testing/ehabi_builder.hpp>

using namespace vtr::unwind;
using namespace vtr::unwind::ehabi;
using vtr::unwind::testing::no_error;
using vtr::unwind::testing::stack_image;
using vtr::unwind::testing::ehabi_tables::cant_unwind;
using vtr::unwind::testing::ehabi_tables::compact;
using vtr::unwind::testing::ehabi_tables::generic;
using vtr::unwind::testing::ehabi_tables::image;
using vtr::unwind::testing::ehabi_tables::inline_pr0;
using vtr::unwind::testing::ehabi_tables::prel31_to;

namespace {

constexpr word exidx_at = 0x00008000;
constexpr word extab_at = 0x00009000;
constexpr word stack_base = 0x20000000;
constexpr word routine = 0x00006001; // a generic personality routine's address
// The first word of an index entry at `exidx_at` for a function at 0x1000, and a second
// word there naming the table entry at `extab_at`.
constexpr word fn_word = prel31_to(0x1000, exidx_at);
constexpr word table_word = prel31_to(extab_at, exidx_at + 4);

// Runs `opcodes` (a pr1 entry in .ARM.extab) on registers whose sp is `stack_base`, over
// a stack holding 16 words 0x100, 0x101, ...: the error, or the registers after.
struct run_result {
  error failure = no_error;
  registers<arm> regs{};
  unwound done{};
};

run_result run(const std::vector<std::uint8_t>& opcodes, registers<arm> regs = {}) {
  image img(exidx_at, extab_at);
  img.add(compact(0x1000, 1, opcodes));
  const auto t = img.tables();
  stack_image<word> stack(stack_base, 16);
  for (word i = 0; i < 16; ++i) {
    stack.store(stack_base + 4 * i, 0x100 + i);
  }
  const auto memory = stack.memory();
  if (regs.value[arm::stack_pointer] == 0) {
    regs.value[arm::stack_pointer] = stack_base;
  }
  const auto e = find_entry(t, 0x1000);
  run_result out;
  if (!e || !*e) {
    out.failure = e.error_or(error::no_entry);
    return out;
  }
  const auto done = execute(t, **e, regs, memory);
  out.regs = regs;
  if (!done) {
    out.failure = done.error();
  } else {
    out.done = *done;
  }
  return out;
}

word sp_of(const registers<arm>& regs) { return regs.value[arm::stack_pointer]; }

} // namespace

TEST_CASE("ehabi: prel31 offsets reach forward and backward") {
  CHECK_EQ(prel31(0x00000010, 0x1000), word{0x1010});
  CHECK_EQ(prel31(0x7ffffff0, 0x1000), word{0x0ff0}); // -16
  CHECK_EQ(prel31(0x80000010, 0x1000), word{0x1010}); // bit 31 is not part of it
}

TEST_CASE("ehabi: the index finds the last function starting at or below the pc") {
  image img(exidx_at, extab_at);
  img.add(inline_pr0(0x1000, {0xb0})).add(cant_unwind(0x2000)).add(inline_pr0(0x3000, {0x01}));
  const auto t = img.tables();
  CHECK(!find_entry(t, 0x0fff).value_or(std::nullopt).has_value()); // below the first
  const auto at = [&](word pc) { return (*find_entry(t, pc))->fnstart; };
  CHECK_EQ(at(0x1000), word{0x1000});
  CHECK_EQ(at(0x1fff), word{0x1000});
  CHECK_EQ(at(0x2000), word{0x2000});
  CHECK_EQ(at(0x2abc), word{0x2000});
  CHECK_EQ(at(0x3000), word{0x3000});
  CHECK_EQ(at(0xfffff000), word{0x3000}); // the last entry covers everything after it
  CHECK(static_cast<int>((*find_entry(t, 0x2000))->kind) == static_cast<int>(model::cant_unwind));
  image empty(exidx_at, extab_at);
  CHECK(!find_entry(empty.tables(), 0x1000).value_or(std::nullopt).has_value());
}

TEST_CASE("ehabi: an inline entry is pr0's three instructions in the index word") {
  image img(exidx_at, extab_at);
  img.add(inline_pr0(0x1000, {0x01, 0xa8, 0xb0}));
  const auto e = **find_entry(img.tables(), 0x1004);
  CHECK(static_cast<int>(e.kind) == static_cast<int>(model::compact));
  CHECK(e.inline_entry);
  CHECK_EQ(e.personality_index, 0);
  CHECK_EQ(e.ehtp, exidx_at + 4);
  CHECK_EQ(e.opcodes, exidx_at + 4);
  CHECK_EQ(e.first_bytes, 3);
  CHECK_EQ(e.more_words, 0);
}

TEST_CASE("ehabi: table entries: pr1's word count and a generic routine's data") {
  image img(exidx_at, extab_at);
  img.add(compact(0x1000, 1, {1, 2, 3, 4, 5, 6, 7}, {0}))
      .add(generic(0x2000, routine, {1, 2, 3, 4}, {0xff, 0xee}));
  const auto t = img.tables();
  const auto pr1 = **find_entry(t, 0x1000);
  CHECK_EQ(pr1.personality_index, 1);
  CHECK(!pr1.inline_entry);
  CHECK_EQ(pr1.ehtp, extab_at);
  CHECK_EQ(pr1.first_bytes, 2);
  CHECK_EQ(pr1.more_words, 2);       // 2 + 4 + 1 instructions
  CHECK_EQ(pr1.data, extab_at + 12); // after the three words
  const auto generic = **find_entry(t, 0x2000);
  CHECK(static_cast<int>(generic.kind) == static_cast<int>(model::generic));
  CHECK_EQ(generic.ehtp, extab_at + 16); // after pr1's entry and its descriptor word
  CHECK_EQ(generic.personality, routine);
  CHECK_EQ(generic.opcodes, extab_at + 20);
  CHECK_EQ(generic.more_words, 1); // 3 + 1 instructions
  CHECK_EQ(generic.data, extab_at + 28);
}

TEST_CASE("ehabi: a malformed index or entry is an error") {
  const auto failure = [](image& img, word pc) {
    return find_entry(img.tables(), pc).error_or(no_error);
  };
  image odd(exidx_at, extab_at);
  odd.add(inline_pr0(0x1000, {})).raw_exidx(0);
  CHECK_EQ(failure(odd, 0x1000), error::malformed); // not whole entries
  image high_bit(exidx_at, extab_at);
  high_bit.raw_exidx(0x80000000U).raw_exidx(1);
  CHECK_EQ(failure(high_bit, 0x1000), error::malformed);
  image inline_index(exidx_at, extab_at);
  inline_index.raw_exidx(fn_word).raw_exidx(0x8100b0b0U); // pr1 cannot be inline
  CHECK_EQ(failure(inline_index, 0x1000), error::malformed);
  image outside(exidx_at, extab_at);
  outside.raw_exidx(fn_word).raw_exidx(prel31_to(0x20000, exidx_at + 4)); // no .ARM.extab there
  CHECK_EQ(failure(outside, 0x1000), error::truncated);
  image reserved(exidx_at, extab_at);
  reserved.raw_exidx(fn_word).raw_exidx(table_word);
  reserved.raw_extab(0x8300b0b0U); // index 3 is reserved
  CHECK_EQ(failure(reserved, 0x1000), error::unsupported);
  image bits(exidx_at, extab_at);
  bits.raw_exidx(fn_word).raw_exidx(table_word);
  bits.raw_extab(0x9000b0b0U); // bits 30-28 are 0
  CHECK_EQ(failure(bits, 0x1000), error::malformed);
  image short_pr1(exidx_at, extab_at);
  short_pr1.raw_exidx(fn_word).raw_exidx(table_word);
  short_pr1.raw_extab(0x8102b0b0U).raw_extab(0xb0b0b0b0U); // two more words, one present
  CHECK_EQ(failure(short_pr1, 0x1000), error::truncated);
  image no_count(exidx_at, extab_at);
  no_count.raw_exidx(fn_word).raw_exidx(table_word);
  no_count.raw_extab(0x00000100U); // a generic routine, then nothing
  CHECK_EQ(failure(no_count, 0x1000), error::truncated);
  image long_generic(exidx_at, extab_at);
  long_generic.raw_exidx(fn_word).raw_exidx(table_word);
  long_generic.raw_extab(0x00000100U).raw_extab(0x01b0b0b0U); // one more word, absent
  CHECK_EQ(failure(long_generic, 0x1000), error::truncated);
}

TEST_CASE("ehabi: instructions are read most significant byte first, then finish") {
  image img(exidx_at, extab_at);
  img.add(compact(0x1000, 2, {1, 2, 3, 4, 5, 6}));
  const auto t = img.tables();
  opcode_stream ops(t, **find_entry(t, 0x1000));
  std::vector<int> seen;
  for (int i = 0; i < 9; ++i) {
    seen.push_back(*ops.next());
  }
  const std::vector<int> expected{1, 2, 3, 4, 5, 6, 0xb0, 0xb0, 0xb0};
  CHECK(seen == expected);
  CHECK(ops.done());
}

TEST_CASE("ehabi: vsp moves up and down by multiples of four") {
  CHECK_EQ(sp_of(run({0x00}).regs), stack_base + 4);
  CHECK_EQ(sp_of(run({0x3f}).regs), stack_base + 0x100);
  CHECK_EQ(sp_of(run({0x02, 0x40}).regs), stack_base + 12 - 4);
  CHECK_EQ(sp_of(run({0x10, 0x7f}).regs), stack_base + 0x44 - 0x100);
  CHECK_EQ(sp_of(run({0xb2, 0x00}).regs), stack_base + 0x204);
  CHECK_EQ(sp_of(run({0xb2, 0x81, 0x01}).regs), stack_base + 0x204 + (0x81 << 2));
}

TEST_CASE("ehabi: finish takes the pc from r14 unless r15 was popped") {
  registers<arm> regs;
  regs.value[arm::return_address] = 0x4321;
  regs.pc = 0x1111;
  CHECK_EQ(run({0xb0}, regs).regs.pc, word{0x4321});
  CHECK_EQ(run({}, regs).regs.pc, word{0x4321}); // an empty stream is "finish"
  const auto popped = run({0x88, 0x00}, regs);   // pop {r15}: pc from the stack
  CHECK_EQ(popped.regs.pc, word{0x100});
  CHECK_EQ(popped.regs.value[arm::return_address], word{0x4321});
}

TEST_CASE("ehabi: pops under masks restore registers lowest first") {
  const auto r4_r14 = run({0xaa}); // pop {r4-r6, r14}
  CHECK_EQ(r4_r14.regs.value[4], word{0x100});
  CHECK_EQ(r4_r14.regs.value[5], word{0x101});
  CHECK_EQ(r4_r14.regs.value[6], word{0x102});
  CHECK_EQ(r4_r14.regs.value[14], word{0x103});
  CHECK_EQ(sp_of(r4_r14.regs), stack_base + 16);
  const auto r4_r7 = run({0xa3}); // pop {r4-r7}
  CHECK_EQ(r4_r7.regs.value[7], word{0x103});
  CHECK_EQ(r4_r7.regs.value[14], word{0});
  const auto mask = run({0x84, 0x81}); // pop {r4, r11, r14}
  CHECK_EQ(mask.regs.value[4], word{0x100});
  CHECK_EQ(mask.regs.value[11], word{0x101});
  CHECK_EQ(mask.regs.value[14], word{0x102});
  CHECK_EQ(mask.regs.value[5], word{0});
  const auto low = run({0xb1, 0x09}); // pop {r0, r3}
  CHECK_EQ(low.regs.value[0], word{0x100});
  CHECK_EQ(low.regs.value[3], word{0x101});
  CHECK_EQ(sp_of(low.regs), stack_base + 8);
}

TEST_CASE("ehabi: a popped r13 becomes the stack pointer, and vsp may come from a register") {
  const auto popped = run({0x82, 0x01}); // pop {r4, r13}
  CHECK_EQ(popped.regs.value[4], word{0x100});
  CHECK_EQ(sp_of(popped.regs), word{0x101});
  registers<arm> regs;
  regs.value[7] = stack_base + 8;
  const auto from_r7 = run({0x97, 0xa8}, regs); // vsp = r7; pop {r4, r14}
  CHECK_EQ(from_r7.regs.value[4], word{0x102});
  CHECK_EQ(from_r7.regs.value[14], word{0x103});
  CHECK_EQ(sp_of(from_r7.regs), stack_base + 16);
}

TEST_CASE("ehabi: floating-point pops are skipped and mark the frame") {
  const auto fstmx = run({0xb3, 0x12}); // d1-d3 by FSTMFDX: 3 doubles and a word
  CHECK_EQ(sp_of(fstmx.regs), stack_base + 28);
  CHECK(fstmx.done.untracked_saved);
  CHECK_EQ(sp_of(run({0xb9}).regs), stack_base + 20);       // d8-d9 by FSTMFDX
  CHECK_EQ(sp_of(run({0xd1}).regs), stack_base + 16);       // d8-d9 by VPUSH
  CHECK_EQ(sp_of(run({0xc9, 0x01}).regs), stack_base + 16); // d0-d1 by VPUSH
  CHECK_EQ(sp_of(run({0xc8, 0xf0}).regs), stack_base + 8);  // d31 by VPUSH
  CHECK(!run({0xa8}).done.untracked_saved);
  CHECK_EQ(run({0xb3, 0xf1}).failure, error::malformed);    // d15-d16 is past FSTMX's
  CHECK_EQ(run({0xc8, 0xf1}).failure, error::malformed);    // d31-d32
  CHECK_EQ(sp_of(run({0xc9, 0xf1}).regs), stack_base + 16); // d15-d16: VPUSH reaches d31
}

TEST_CASE("ehabi: refuse to unwind stops the frame") {
  const auto refused = run({0x80, 0x00});
  CHECK_EQ(refused.failure, no_error);
  CHECK(refused.done.refused);
}

TEST_CASE("ehabi: spare, reserved and WMMX instructions are refused") {
  CHECK_EQ(run({0x9d}).failure, error::malformed); // vsp = r13
  CHECK_EQ(run({0x9f}).failure, error::malformed); // vsp = r15
  CHECK_EQ(run({0xb1, 0x00}).failure, error::malformed);
  CHECK_EQ(run({0xb1, 0x10}).failure, error::malformed);
  CHECK_EQ(run({0xb4}).failure, error::malformed);
  CHECK_EQ(run({0xb7}).failure, error::malformed);
  CHECK_EQ(run({0xca}).failure, error::malformed);
  CHECK_EQ(run({0xcf}).failure, error::malformed);
  CHECK_EQ(run({0xd8}).failure, error::malformed);
  CHECK_EQ(run({0xff}).failure, error::malformed);
  CHECK_EQ(run({0xc0}).failure, error::unsupported); // wR10
  CHECK_EQ(run({0xc6, 0x00}).failure, error::unsupported);
  CHECK_EQ(run({0xc7, 0x01}).failure, error::unsupported); // wCGR0
  CHECK_EQ(run({0xc7, 0x00}).failure, error::malformed);
  CHECK_EQ(run({0xc7, 0x10}).failure, error::malformed);
}

// A pr1 entry of one word whose two instruction bytes are `first` and `second`, run on an
// empty stack: the error.
error run_word(std::uint8_t first, std::uint8_t second) {
  image img(exidx_at, extab_at);
  img.raw_exidx(fn_word).raw_exidx(table_word);
  img.raw_extab(0x81000000U | static_cast<word>(first) << 8 | second);
  const auto t = img.tables();
  stack_image<word> stack(stack_base, 4);
  registers<arm> regs;
  regs.value[arm::stack_pointer] = stack_base;
  const auto memory = stack.memory();
  return execute(t, **find_entry(t, 0x1000), regs, memory).error_or(no_error);
}

TEST_CASE("ehabi: a two-byte instruction or a ULEB128 cut short is truncated") {
  CHECK_EQ(run_word(0x00, 0x84), error::truncated); // pop under a mask, no mask byte
  CHECK_EQ(run_word(0x00, 0xb1), error::truncated);
  CHECK_EQ(run_word(0x00, 0xb3), error::truncated);
  CHECK_EQ(run_word(0x00, 0xc7), error::truncated);
  CHECK_EQ(run_word(0x00, 0xb2), error::truncated); // vsp += ULEB128, no ULEB128
  CHECK_EQ(run_word(0xb2, 0x81), error::truncated); // a ULEB128 whose last byte is missing
  CHECK_EQ(run_word(0x00, 0x00), no_error);
}

TEST_CASE("ehabi: a ULEB128 past 32 bits is malformed") {
  CHECK_EQ(run({0xb2, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01}).failure, error::malformed); // 6 bytes
  CHECK_EQ(run({0xb2, 0xff, 0xff, 0xff, 0xff, 0x10}).failure, error::malformed);
  CHECK_EQ(sp_of(run({0xb2, 0xff, 0xff, 0xff, 0xff, 0x0f}).regs),
           static_cast<word>(stack_base + 0x204 + (0xffffffffU << 2)));
}

TEST_CASE("ehabi: a pop the memory refuses is a memory error") {
  registers<arm> regs;
  regs.value[arm::stack_pointer] = stack_base + 60; // the last word: a pop of two leaves it
  CHECK_EQ(run({0xa8}, regs).failure, error::memory);
  regs.value[arm::stack_pointer] = stack_base + 64;
  CHECK_EQ(run({0xb1, 0x01}, regs).failure, error::memory);
}
