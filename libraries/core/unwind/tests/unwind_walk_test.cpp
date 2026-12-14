// Walking hand-written stacks (DWARF 5, section 6.4.4): frames on x86-64, AArch64 and RV32
// stepped to the caller's registers through their rows, trap frames looked up at their
// exact pc, expression rules, and the bounds that stop a looping or broken table.
#include <cstdint>

#include <vtr/testing/testing.hpp>
#include <vtr/unwind/frame.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::unwind;
using vtr::unwind::testing::bytes;
using vtr::unwind::testing::cie_spec;
using vtr::unwind::testing::eh_frame;
using vtr::unwind::testing::no_error;
using vtr::unwind::testing::stack_image;

namespace {

// x86-64: A (outermost) called B at 0x401020; B (frame pointer) called C at 0x402030;
// C pushed rbx and stands at 0x403005.
struct x86_stack {
  static constexpr std::uint64_t fn_a = 0x401000;
  static constexpr std::uint64_t fn_b = 0x402000;
  static constexpr std::uint64_t fn_c = 0x403000;
  eh_frame<std::uint64_t> frame{0x20000};
  bytes hdr;
  stack_image<std::uint64_t> stack{0x7000, 64};
  registers<x86_64> start;

  x86_stack() {
    const auto cie = frame.cie({.instructions = bytes{0x0c, 7, 8, 0x90, 1}});
    frame.fde(cie, fn_a, 0x100, bytes{0x07, 16}); // RA undefined
    frame.fde(cie, fn_b, 0x100, bytes{0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6});
    frame.fde(cie, fn_c, 0x100, bytes{0x41, 0x0e, 16, 0x83, 2}); // rbx at CFA - 16
    frame.terminate();
    hdr = frame.search_table(0x18000);
    stack.store(0x70f8, fn_a + 0x20); // B's return address
    stack.store(0x70f0, 0xaaaa);      // A's rbp
    stack.store(0x70d8, fn_b + 0x30); // C's return address
    stack.store(0x70d0, 0xbbbb);      // B's rbx
    start.pc = fn_c + 5;
    start.value[7] = 0x70d0;
    start.value[6] = 0x70f0;
    start.value[3] = 0xcccc;
    start.value[12] = 0x1212; // callee-saved, untouched: the same in every frame
  }
  [[nodiscard]] tables<std::uint64_t> tabs() const {
    return {{std::span<const std::byte>(hdr.data()), 0x18000}, frame.view()};
  }
};

} // namespace

TEST_CASE("walk: x86-64 frames to the outermost, registers restored by the rows") {
  const x86_stack s;
  const auto tabs = s.tabs();
  const auto memory = s.stack.memory();
  cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, s.start);

  REQUIRE(*c.locate());
  CHECK_EQ(c.context().region_start, x86_stack::fn_c);
  CHECK_EQ(c.context().cfa, 0x70e0U);
  REQUIRE(c.step().has_value());
  CHECK_EQ(c.context().regs.pc, x86_stack::fn_b + 0x30);
  CHECK_EQ(c.context().regs.value[7], 0x70e0U);
  CHECK_EQ(c.context().regs.value[3], 0xbbbbU);
  CHECK_EQ(c.context().regs.value[6], 0x70f0U);

  REQUIRE(*c.locate());
  CHECK_EQ(c.context().region_start, x86_stack::fn_b);
  CHECK_EQ(c.context().cfa, 0x7100U);
  REQUIRE(c.step().has_value());
  CHECK_EQ(c.context().regs.pc, x86_stack::fn_a + 0x20);
  CHECK_EQ(c.context().regs.value[7], 0x7100U);
  CHECK_EQ(c.context().regs.value[6], 0xaaaaU);
  CHECK_EQ(c.context().regs.value[12], 0x1212U);

  REQUIRE(*c.locate());
  CHECK_EQ(c.context().region_start, x86_stack::fn_a);
  REQUIRE(c.step().has_value());
  CHECK_EQ(c.context().regs.pc, 0U);
  CHECK(!*c.locate()); // the end of the stack
  CHECK(c.step().error_or(no_error) == error::no_entry);
}

TEST_CASE("walk: a return address is looked up at pc - 1") {
  x86_stack s;
  // C's caller returns to the first byte after B: the call was B's last instruction.
  s.stack.store(0x70d8, x86_stack::fn_b + 0x100);
  const auto tabs = s.tabs();
  const auto memory = s.stack.memory();
  cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, s.start);
  REQUIRE(*c.locate());
  REQUIRE(c.step().has_value());
  REQUIRE(*c.locate());
  CHECK_EQ(c.context().region_start, x86_stack::fn_b);
}

TEST_CASE("walk: a pc no FDE covers is the end of the stack") {
  x86_stack s;
  s.start.pc = 0x500000;
  const auto tabs = s.tabs();
  const auto memory = s.stack.memory();
  cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, s.start);
  CHECK(!*c.locate());
}

TEST_CASE("walk: the frame a trap frame returns to is looked up at its exact pc") {
  eh_frame<std::uint64_t> f(0x20000);
  const auto trap = f.cie({.signal_frame = true, .instructions = bytes{0x0c, 7, 8, 0x90, 1}});
  const auto plain = f.cie({.instructions = bytes{0x0c, 7, 8, 0x90, 1}});
  f.fde(trap, 0x404000, 0x10, bytes{});
  f.fde(plain, 0x405000, 0x10, bytes{0x07, 16});
  f.terminate();
  stack_image<std::uint64_t> stack(0x7000, 8);
  stack.store(0x7000, 0x405000); // the interrupted pc: F's first instruction
  registers<x86_64> start;
  start.pc = 0x404004;
  start.value[7] = 0x7000;
  const tables<std::uint64_t> tabs{{}, f.view()};
  const auto memory = stack.memory();
  cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, start);
  REQUIRE(*c.locate());
  CHECK(c.context().signal_frame);
  REQUIRE(c.step().has_value());
  CHECK(c.context().exact_pc);
  REQUIRE(*c.locate());
  CHECK_EQ(c.context().region_start, 0x405000U);
}

TEST_CASE("walk: expression rules for the CFA and registers") {
  eh_frame<std::uint64_t> f(0x20000);
  const auto cie = f.cie({.instructions = bytes{}});
  bytes program;
  program.u8(0x0f).block(bytes{0x77, 16});               // CFA = rsp + 16
  program.u8(0x10).uleb(16).block(bytes{0x08, 8, 0x1c}); // RA at CFA - 8
  program.u8(0x16).uleb(3).block(bytes{0x23, 5});        // rbx = CFA + 5
  program.u8(0x10).uleb(6).block(bytes{0x08, 16, 0x1c}); // rbp at CFA - 16
  f.fde(cie, 0x401000, 0x10, program);
  f.terminate();
  stack_image<std::uint64_t> stack(0x7000, 8);
  stack.store(0x7008, 0x999);
  stack.store(0x7000, 0x5555);
  registers<x86_64> start;
  start.pc = 0x401004;
  start.value[7] = 0x7000;
  const tables<std::uint64_t> tabs{{}, f.view()};
  const auto memory = stack.memory();
  cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, start);
  REQUIRE(*c.locate());
  CHECK_EQ(c.context().cfa, 0x7010U);
  REQUIRE(c.step().has_value());
  CHECK_EQ(c.context().regs.pc, 0x999U);
  CHECK_EQ(c.context().regs.value[3], 0x7015U);
  CHECK_EQ(c.context().regs.value[6], 0x5555U);
  CHECK_EQ(c.context().regs.value[7], 0x7010U);
}

TEST_CASE("walk: a load outside the stack, a step in place and a loop are stopped") {
  x86_stack s;
  s.start.value[7] = 0x9000; // the return address is read outside the stack image
  const auto memory = s.stack.memory();
  {
    const auto tabs = s.tabs();
    cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, s.start);
    REQUIRE(*c.locate());
    CHECK(c.step().error_or(no_error) == error::memory);
  }
  // A frame whose CFA is its own sp and whose return address is itself steps in place.
  eh_frame<std::uint64_t> f(0x20000);
  const auto cie = f.cie({.instructions = bytes{0x0c, 7, 0, 0x09, 16, 16}});
  f.fde(cie, 0x401000, 0x10, bytes{});
  f.terminate();
  const tables<std::uint64_t> tabs{{}, f.view()};
  registers<x86_64> start;
  start.pc = 0x401004;
  start.value[16] = 0x401004;
  start.value[7] = 0x7000;
  {
    cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, start);
    REQUIRE(*c.locate());
    CHECK(c.step().error_or(no_error) == error::malformed);
  }
}

TEST_CASE("walk: two frames that return to each other stop at the frame bound") {
  // X returns to Y (its RA at CFA + 0), Y to X (CFA + 8); neither moves the CFA.
  eh_frame<std::uint64_t> f(0x20000);
  const auto cie = f.cie({.instructions = bytes{0x0c, 7, 0}});
  f.fde(cie, 0x401000, 0x10, bytes{0x90, 0});        // RA at CFA + 0
  f.fde(cie, 0x402000, 0x10, bytes{0x11, 16, 0x7f}); // RA at CFA + 8 (offset_extended_sf -1)
  f.terminate();
  stack_image<std::uint64_t> stack(0x7000, 4);
  stack.store(0x7000, 0x402004);
  stack.store(0x7008, 0x401004);
  registers<x86_64> start;
  start.pc = 0x401004;
  start.value[7] = 0x7000;
  const tables<std::uint64_t> tabs{{}, f.view()};
  const auto memory = stack.memory();
  cursor<x86_64, bounded_memory<std::uint64_t>> c(tabs, memory, start);
  std::size_t frames = 0;
  std::expected<void, error> last;
  while (frames <= max_frames + 1) {
    REQUIRE(*c.locate());
    last = c.step();
    if (!last) {
      break;
    }
    ++frames;
  }
  REQUIRE(!last.has_value());
  CHECK(last.error_or(no_error) == error::limit);
  CHECK_EQ(frames, max_frames);
}

TEST_CASE("walk: AArch64 frame records, and a signed return address refused") {
  eh_frame<std::uint64_t> f(0x20000);
  const cie_spec spec{.code_alignment = 4,
                      .data_alignment = -8,
                      .return_column = 30,
                      .instructions = bytes{0x0c, 31, 0}};
  const auto cie = f.cie(spec);
  f.fde(cie, 0x401000, 0x100, bytes{0x07, 30});
  f.fde(cie, 0x402000, 0x100, bytes{0x41, 0x0e, 16, 0x9d, 2, 0x9e, 1, 0x41, 0x0d, 29});
  f.fde(cie, 0x403000, 0x100, bytes{0x2d, 0x41, 0x0e, 16, 0x9d, 2, 0x9e, 1});
  f.terminate();
  stack_image<std::uint64_t> stack(0x7000, 8);
  stack.store(0x7000, 0x7200);   // the caller's x29
  stack.store(0x7008, 0x401044); // x30
  registers<aarch64> start;
  start.pc = 0x402010;
  start.value[31] = 0x7000;
  start.value[29] = 0x7000;
  start.value[32] = 0xd8d8; // d8: callee-saved, untouched
  const tables<std::uint64_t> tabs{{}, f.view()};
  const auto memory = stack.memory();
  cursor<aarch64, bounded_memory<std::uint64_t>> c(tabs, memory, start);
  REQUIRE(*c.locate());
  CHECK_EQ(c.context().cfa, 0x7010U);
  REQUIRE(c.step().has_value());
  CHECK_EQ(c.context().regs.pc, 0x401044U);
  CHECK_EQ(c.context().regs.value[31], 0x7010U);
  CHECK_EQ(c.context().regs.value[29], 0x7200U);
  CHECK_EQ(c.context().regs.value[30], 0x401044U);
  CHECK_EQ(c.context().regs.value[32], 0xd8d8U);
  REQUIRE(*c.locate());
  REQUIRE(c.step().has_value());
  CHECK(!*c.locate());

  start.pc = 0x403010;
  cursor<aarch64, bounded_memory<std::uint64_t>> signed_ra(tabs, memory, start);
  REQUIRE(*signed_ra.locate());
  CHECK(signed_ra.step().error_or(no_error) == error::unsupported);
}

TEST_CASE("walk: RV32 frames") {
  using word = std::uint32_t;
  eh_frame<word> f(0x80020000U);
  const cie_spec spec{.code_alignment = 1,
                      .data_alignment = -4,
                      .return_column = 1,
                      .instructions = bytes{0x0c, 2, 0}};
  const auto cie = f.cie(spec);
  f.fde(cie, 0x80000000U, 0x100, bytes{0x07, 1});
  f.fde(cie, 0x80001000U, 0x100, bytes{0x42, 0x0e, 16, 0x42, 0x81, 1, 0x42, 0x88, 2});
  f.terminate();
  stack_image<word> stack(0x8000f000U, 8);
  stack.store(0x8000f00cU, 0x80000020U); // ra
  stack.store(0x8000f008U, 0x1234U);     // the caller's s0
  registers<riscv32> start;
  start.pc = 0x80001010U;
  start.value[2] = 0x8000f000U;
  start.value[8] = 0x8000f010U;
  start.value[9] = 0x9999U; // s1: callee-saved, untouched
  const tables<word> tabs{{}, f.view()};
  const auto memory = stack.memory();
  cursor<riscv32, bounded_memory<word>> c(tabs, memory, start);
  REQUIRE(*c.locate());
  CHECK_EQ(c.context().cfa, 0x8000f010U);
  REQUIRE(c.step().has_value());
  CHECK_EQ(c.context().regs.pc, 0x80000020U);
  CHECK_EQ(c.context().regs.value[2], 0x8000f010U);
  CHECK_EQ(c.context().regs.value[8], 0x1234U);
  CHECK_EQ(c.context().regs.value[9], 0x9999U);
  REQUIRE(*c.locate());
  CHECK_EQ(c.context().region_start, 0x80000000U);
  REQUIRE(c.step().has_value());
  CHECK(!*c.locate());
}
