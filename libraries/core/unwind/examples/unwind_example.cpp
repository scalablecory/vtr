// unwind: the rows of a function's call frame information. Builds the .eh_frame a
// compiler emits for an x86-64 function with a frame pointer, finds its FDE through the
// search table, and prints the CFA rule and the saved registers at each instruction
// boundary of the prologue and the epilogue, then walks one frame up a stack image.
#include <cstdio>

#include <vtr/unwind/frame.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::unwind;
using vtr::unwind::testing::bytes;
using vtr::unwind::testing::eh_frame;
using vtr::unwind::testing::stack_image;

int main() {
  using word = std::uint64_t;
  constexpr word function = 0x401000;
  eh_frame<word> frame(0x20000);
  const auto cie = frame.cie({.instructions = bytes{0x0c, 7, 8, 0x90, 1}});
  // push rbp; mov rbp, rsp; ... ; pop rbp (at +0x20); ret
  frame.fde(cie, function, 0x22, bytes{0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0x5c, 0x0c, 7, 8});
  frame.terminate();
  const bytes hdr = frame.search_table(0x18000);
  const tables<word> tabs{{std::span<const std::byte>(hdr.data()), 0x18000}, frame.view()};
  const bounded_memory<word> no_memory{};

  const auto f = find_fde(tabs, function + 4, no_memory);
  if (!f) {
    return 1;
  }
  for (const word at : {word{0}, word{1}, word{4}, word{0x20}, word{0x21}}) {
    const auto r = compute_row<x86_64>(tabs.eh_frame, *f, function + at, no_memory);
    if (!r) {
      return 1;
    }
    std::printf("+0x%02llx: CFA = %s%+lld", static_cast<unsigned long long>(at),
                r->cfa.column == 6 ? "rbp" : "rsp", static_cast<long long>(r->cfa.offset));
    if (r->rules[6].kind == rule_kind::offset) {
      std::printf(", rbp at CFA%+d", r->rules[6].value);
    }
    std::printf(", return address at CFA%+d\n", r->rules[16].value);
  }

  stack_image<word> stack(0x7000, 4);
  stack.store(0x7000, 0x7100);   // the caller's rbp
  stack.store(0x7008, 0x402345); // the return address
  registers<x86_64> regs;
  regs.pc = function + 8;
  regs.value[7] = 0x6fe0;
  regs.value[6] = 0x7000;
  const auto memory = stack.memory();
  cursor<x86_64, bounded_memory<word>> c(tabs, memory, regs);
  if (!c.locate() || !c.step()) {
    return 1;
  }
  std::printf("caller: pc 0x%llx, rsp 0x%llx, rbp 0x%llx\n",
              static_cast<unsigned long long>(c.context().regs.pc),
              static_cast<unsigned long long>(c.context().regs.value[7]),
              static_cast<unsigned long long>(c.context().regs.value[6]));
  return c.context().regs.pc == 0x402345 ? 0 : 1;
}
