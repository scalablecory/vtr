// The row interpreter (DWARF 5, sections 6.4.1 and 6.4.2): the row at each pc of
// hand-written prologues on x86-64, AArch64 and RV32, every call frame instruction, and
// the bounds and refusals.
#include <cstdint>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/rows.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::unwind;
using vtr::unwind::testing::bytes;
using vtr::unwind::testing::cie_spec;
using vtr::unwind::testing::eh_frame;
using vtr::unwind::testing::no_error;

namespace {

constexpr std::uint64_t frame_at = 0x20000;
constexpr std::uint64_t fn = 0x401000;

// The x86-64 CIE compilers emit: CFA = rsp + 8, return address at CFA - 8.
bytes x86_cie_program() { return bytes{0x0c, 7, 8, 0x90, 1}; }

// The row of an FDE holding `program`, at `pc`, under the x86-64 CIE.
template <class Arch = x86_64>
std::expected<row<Arch>, error> row_at(const bytes& program, typename Arch::word pc,
                                       cie_spec spec = {.instructions = x86_cie_program()}) {
  eh_frame<typename Arch::word> f(static_cast<typename Arch::word>(frame_at));
  const auto c = f.cie(spec);
  const auto at = f.fde(c, static_cast<typename Arch::word>(fn), 0x100, program);
  const auto parsed = parse_fde(f.view(), at, bounded_memory<typename Arch::word>{});
  if (!parsed) {
    return std::unexpected(parsed.error());
  }
  return compute_row<Arch>(f.view(), *parsed, pc, bounded_memory<typename Arch::word>{});
}

// push rbp (1 byte); mov rbp, rsp (3 bytes); ...; pop rbp at +0x20; ret at +0x21.
bytes x86_frame_pointer_prologue() {
  return bytes{0x41, 0x0e, 16, 0x86, 2, // +1: CFA = rsp + 16, rbp at CFA - 16
               0x43, 0x0d, 6,           // +4: CFA = rbp + 16
               0x5c, 0x0c, 7,  8};      // +0x20: CFA = rsp + 8
}

} // namespace

TEST_CASE("rows: an x86-64 frame-pointer prologue, row by row") {
  const auto entry = row_at(x86_frame_pointer_prologue(), fn);
  REQUIRE(entry.has_value());
  CHECK_EQ(entry->cfa.column, 7U);
  CHECK_EQ(entry->cfa.offset, 8);
  CHECK(entry->rules[16].kind == rule_kind::offset);
  CHECK_EQ(entry->rules[16].value, -8);
  CHECK(entry->rules[6].kind == rule_kind::same_value);

  const auto pushed = row_at(x86_frame_pointer_prologue(), fn + 1);
  CHECK_EQ(pushed->cfa.offset, 16);
  CHECK(pushed->rules[6].kind == rule_kind::offset);
  CHECK_EQ(pushed->rules[6].value, -16);
  CHECK_EQ(pushed->location, fn + 1);

  const auto body = row_at(x86_frame_pointer_prologue(), fn + 0x1f);
  CHECK_EQ(body->cfa.column, 6U);
  CHECK_EQ(body->cfa.offset, 16);
  CHECK_EQ(body->location, fn + 4);

  const auto epilogue = row_at(x86_frame_pointer_prologue(), fn + 0x20);
  CHECK_EQ(epilogue->cfa.column, 7U);
  CHECK_EQ(epilogue->cfa.offset, 8);
}

TEST_CASE("rows: the advance forms and set_loc scale and stop at the pc") {
  const bytes program = bytes()
                            .u8(0x02)
                            .u8(2)
                            .u8(0x0e)
                            .u8(24) // advance_loc1 2*4
                            .u8(0x03)
                            .u16(4)
                            .u8(0x0e)
                            .u8(32) // advance_loc2 4*4
                            .u8(0x04)
                            .u32(8)
                            .u8(0x0e)
                            .u8(40) // advance_loc4 8*4
                            .u8(0x01)
                            .u64(fn + 0x80)
                            .u8(0x0e)
                            .u8(48); // set_loc (absptr)
  const cie_spec spec{.code_alignment = 4, .pcrel = false, .instructions = x86_cie_program()};
  CHECK_EQ(row_at(program, fn + 7, spec)->cfa.offset, 8);
  CHECK_EQ(row_at(program, fn + 8, spec)->cfa.offset, 24);
  CHECK_EQ(row_at(program, fn + 24, spec)->cfa.offset, 32);
  CHECK_EQ(row_at(program, fn + 56, spec)->cfa.offset, 40);
  CHECK_EQ(row_at(program, fn + 0x7f, spec)->cfa.offset, 40);
  CHECK_EQ(row_at(program, fn + 0x80, spec)->cfa.offset, 48);
}

TEST_CASE("rows: remember and restore state, and restore to the CIE's rule") {
  const bytes program{0x41, 0x0e, 16,   0x86, 2, // +1: rbp saved
                      0x0a,                      // remember
                      0x41, 0xc6, 0x0e, 8,       // +2: restore rbp, CFA = rsp + 8
                      0x41, 0x0b};               // +3: restore_state
  const auto saved = row_at(program, fn + 1);
  CHECK(saved->rules[6].kind == rule_kind::offset);
  const auto restored = row_at(program, fn + 2);
  CHECK(restored->rules[6].kind == rule_kind::same_value);
  CHECK_EQ(restored->cfa.offset, 8);
  const auto back = row_at(program, fn + 3);
  CHECK(back->rules[6].kind == rule_kind::offset);
  CHECK_EQ(back->cfa.offset, 16);
  // restore_extended reaches the return address column's CIE rule
  const auto ra = row_at(bytes{0x07, 16, 0x06, 16}, fn);
  CHECK(ra->rules[16].kind == rule_kind::offset);
}

TEST_CASE("rows: the remembered-state bound and an unmatched restore") {
  bytes deep;
  for (std::size_t i = 0; i < 4; ++i) { // remember_depth, as a literal
    deep.u8(0x0a);
  }
  CHECK(row_at(deep, fn).has_value());
  deep.u8(0x0a);
  CHECK(row_at(deep, fn).error_or(no_error) == error::limit);
  CHECK(row_at(bytes{0x0b}, fn).error_or(no_error) == error::malformed);
  // A restore in the CIE has no initial row to restore to.
  CHECK(row_at(bytes{}, fn, {.instructions = bytes{0xc6}}).error_or(no_error) == error::malformed);
}

TEST_CASE("rows: every register rule") {
  const bytes program = bytes()
                            .u8(0x05)
                            .uleb(3)
                            .uleb(2) // offset_extended rbx
                            .u8(0x11)
                            .uleb(12)
                            .sleb(-3) // offset_extended_sf r12
                            .u8(0x2f)
                            .uleb(13)
                            .uleb(4) // GNU negative offset r13
                            .u8(0x14)
                            .uleb(14)
                            .uleb(1) // val_offset r14
                            .u8(0x15)
                            .uleb(15)
                            .sleb(-1) // val_offset_sf r15
                            .u8(0x09)
                            .uleb(1)
                            .uleb(2) // rdx in rcx
                            .u8(0x07)
                            .uleb(0) // rax undefined
                            .u8(0x08)
                            .uleb(3) // rbx same value
                            .u8(0x10)
                            .uleb(6)
                            .block(bytes{0x31}) // expression rbp
                            .u8(0x16)
                            .uleb(5)
                            .block(bytes{0x32}); // val_expression rdi
  const auto r = row_at(program, fn);
  REQUIRE(r.has_value());
  CHECK(r->rules[3].kind == rule_kind::same_value);
  CHECK(r->rules[12].kind == rule_kind::offset);
  CHECK_EQ(r->rules[12].value, 24);
  CHECK(r->rules[13].kind == rule_kind::offset);
  CHECK_EQ(r->rules[13].value, 32);
  CHECK(r->rules[14].kind == rule_kind::val_offset);
  CHECK_EQ(r->rules[14].value, -8);
  CHECK(r->rules[15].kind == rule_kind::val_offset);
  CHECK_EQ(r->rules[15].value, 8);
  CHECK(r->rules[1].kind == rule_kind::in_register);
  CHECK_EQ(r->rules[1].value, 2);
  CHECK(r->rules[0].kind == rule_kind::undefined);
  CHECK(r->rules[6].kind == rule_kind::expression);
  CHECK(r->rules[5].kind == rule_kind::val_expression);
}

TEST_CASE("rows: CFA forms, and an offset change under an expression CFA") {
  const auto sf = row_at(bytes().u8(0x12).uleb(6).sleb(-2), fn); // def_cfa_sf rbp, 16
  CHECK_EQ(sf->cfa.column, 6U);
  CHECK_EQ(sf->cfa.offset, 16);
  const auto sf_offset = row_at(bytes().u8(0x13).sleb(-3), fn); // def_cfa_offset_sf 24
  CHECK_EQ(sf_offset->cfa.offset, 24);
  const auto expr = row_at(bytes().u8(0x0f).block(bytes{0x77, 8}), fn);
  CHECK(expr->cfa.expression);
  CHECK(row_at(bytes().u8(0x0f).block(bytes{0x77, 8}).u8(0x0e).u8(8), fn).error_or(no_error) ==
        error::malformed);
  CHECK(row_at(bytes().u8(0x0f).block(bytes{0x77, 8}).u8(0x0d).u8(6), fn).error_or(no_error) ==
        error::malformed);
  CHECK(row_at(bytes().u8(0x0c).uleb(40).uleb(8), fn).error_or(no_error) == error::bad_register);
}

TEST_CASE("rows: untracked registers, factored overflow and unknown opcodes") {
  // xmm registers (17 and up) are not tracked: their rules are passed over (an ms_abi
  // function saves xmm6 to xmm15), and the tracked rules stay as they were.
  const auto passed = row_at(
      bytes().u8(0x07).uleb(17).u8(0x08).uleb(40).u8(0x05).uleb(23).uleb(4).u8(0x86).u8(2), fn);
  REQUIRE(passed.has_value());
  CHECK(passed->rules[6].kind == rule_kind::offset);
  CHECK_EQ(passed->rules[6].value, -16);
  CHECK(passed->rules[0].kind == rule_kind::same_value);
  // A register another rule reads must be tracked.
  CHECK(row_at(bytes().u8(0x09).uleb(3).uleb(17), fn).error_or(no_error) == error::bad_register);
  // an offset that does not fit the rule's 32 bits
  CHECK(row_at(bytes().u8(0x05).uleb(3).uleb(0x10000000), fn).has_value()); // -2^31 fits
  CHECK(row_at(bytes().u8(0x05).uleb(3).uleb(0x10000001), fn).error_or(no_error) == error::limit);
  CHECK(row_at(bytes().u8(0x05).uleb(3).uleb(~std::uint64_t{0}), fn).error_or(no_error) ==
        error::limit);
  CHECK(row_at(bytes().u8(0x0c).uleb(7).uleb(~std::uint64_t{0}), fn).error_or(no_error) ==
        error::limit);
  CHECK(row_at(bytes{0x1c}, fn).error_or(no_error) == error::unsupported);
  CHECK(row_at(bytes{0x2d}, fn).error_or(no_error) ==
        error::unsupported); // no RA signing on x86-64
  CHECK(row_at(bytes{0x0c, 7}, fn).error_or(no_error) == error::truncated);
  CHECK(row_at(bytes{0x00, 0x00}, fn).has_value()); // nop
}

TEST_CASE("rows: a saved untracked register is recorded, and restore_state forgets it") {
  // undefined and same_value for xmm0 save nothing; offset_extended for xmm6 does.
  const auto unsaved = row_at(bytes().u8(0x07).uleb(17).u8(0x08).uleb(18), fn);
  REQUIRE(unsaved.has_value());
  CHECK(!unsaved->untracked_saved);
  const auto saved = row_at(bytes().u8(0x05).uleb(23).uleb(4), fn);
  REQUIRE(saved.has_value());
  CHECK(saved->untracked_saved);
  // remember; save xmm6 at +1; restore_state at +2: the row there saves nothing again.
  const bytes program = bytes().u8(0x0a).u8(0x41).u8(0x05).uleb(23).uleb(4).u8(0x41).u8(0x0b);
  CHECK(row_at(program, fn + 1)->untracked_saved);
  CHECK(!row_at(program, fn + 2)->untracked_saved);
  // a val_offset or expression rule saves it too
  CHECK(row_at(bytes().u8(0x14).uleb(24).uleb(1), fn)->untracked_saved);
}

TEST_CASE("rows: GNU_args_size is carried in the row") {
  const auto r = row_at(bytes{0x41, 0x2e, 16}, fn + 1);
  CHECK_EQ(r->args_size, 16U);
  CHECK_EQ(row_at(bytes{0x41, 0x2e, 16}, fn)->args_size, 0U);
}

TEST_CASE("rows: an AArch64 prologue with a signed return address and d8") {
  // stp x29, x30, [sp, #-32]!; mov x29, sp; stp d8, d9, [sp, #16]
  const cie_spec spec{.code_alignment = 4,
                      .data_alignment = -8,
                      .return_column = 30,
                      .instructions = bytes{0x0c, 31, 0}};
  const bytes program{0x2d,                                 // paciasp at entry
                      0x41, 0x0e, 32, 0x9d, 4,    0x9e, 3,  // +4: CFA sp+32, x29 -32, x30 -24
                      0x41, 0x0d, 29,                       // +8: CFA x29+32
                      0x41, 0x05, 72, 2,    0x05, 73,   1}; // +12: d8 -16, d9 -8
  const auto r = row_at<aarch64>(program, fn + 12, spec);
  REQUIRE(r.has_value());
  CHECK(r->return_address_signed);
  CHECK_EQ(r->cfa.column, 29U);
  CHECK_EQ(r->rules[29].value, -32);
  CHECK_EQ(r->rules[30].value, -24);
  CHECK_EQ(r->rules[32].value, -16); // d8 is column 32
  CHECK_EQ(r->rules[33].value, -8);
  const auto twice = row_at<aarch64>(bytes{0x2d, 0x2d}, fn, spec);
  CHECK(!twice->return_address_signed);
}

TEST_CASE("rows: an RV32 prologue") {
  // addi sp, sp, -16; sw ra, 12(sp); sw s0, 8(sp); addi s0, sp, 16
  const cie_spec spec{.code_alignment = 1,
                      .data_alignment = -4,
                      .return_column = 1,
                      .instructions = bytes{0x0c, 2, 0}};
  const bytes program{0x42, 0x0e, 16, // +2 (compressed): CFA sp+16
                      0x42, 0x81, 1,  // +4: ra at -4
                      0x42, 0x88, 2,  // +6: s0 at -8
                      0x42, 0x0d, 8}; // +8: CFA s0+16
  const auto r = row_at<riscv32>(program, static_cast<std::uint32_t>(fn + 9), spec);
  REQUIRE(r.has_value());
  CHECK_EQ(r->cfa.column, 8U);
  CHECK_EQ(r->cfa.offset, 16);
  CHECK_EQ(r->rules[1].value, -4);
  CHECK_EQ(r->rules[8].value, -8);
  // f0 (DWARF 32) is not tracked under ilp32: a CFA on it is refused.
  CHECK(row_at<riscv32>(bytes{0x0c, 32, 0}, static_cast<std::uint32_t>(fn), spec)
            .error_or(no_error) == error::bad_register);
}
