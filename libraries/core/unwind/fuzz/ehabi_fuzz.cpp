// Fuzzes the Arm EHABI unwinder on index and table bytes and a stack it does not trust:
// every .ARM.exidx entry looked up at its function's start and just after it, its
// unwinding instructions run on registers over the stack image, and the engine's
// backtrace and search phase from each function with the compact routines (a generic
// entry is unwound by its instructions, as GCC's routine does). Every load goes through
// bounded_memory, so nothing outside the input is read; `max_frames` ends every walk.
//
// Input: .ARM.exidx length (2 bytes LE), .ARM.extab length (2 bytes LE), then the
// index (placed at 0x8000), the table (at 0x9000) and the stack (at 0x20000000).
// Seeds: fuzz/ehabi_corpus/, from fuzz/ehabi_seeds.py.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <vtr/unwind/ehabi_raise.hpp>

using vtr::unwind::arm;
using vtr::unwind::bounded_memory;
using vtr::unwind::max_frames;
using vtr::unwind::reason;
using vtr::unwind::registers;
using namespace vtr::unwind::ehabi;

namespace {

constexpr word exidx_at = 0x8000;
constexpr word extab_at = 0x9000;
constexpr word stack_at = 0x20000000;
constexpr std::size_t max_entries = 64;

reason count_frame(context* /*frame*/, void* argument) noexcept {
  ++*static_cast<std::size_t*>(argument);
  return reason::no_reason;
}

void run(std::span<const std::byte> exidx, std::span<const std::byte> extab,
         std::span<const std::byte> stack) {
  const tables t{.exidx = {exidx, exidx_at}, .extab = {extab, extab_at}};
  const bounded_memory<word> memory{{stack, stack_at}};
  const auto routines = [&](int st, control_block* /*exception*/, context* frame) {
    if (frame->frame.kind == model::generic) {
      return (st & state::action_mask) == state::virtual_unwind_frame
                 ? unwind_frame(t, *frame, memory)
                 : reason::failure;
    }
    return compact_personality(st, t, *frame, memory);
  };
  const engine e(t, routines);
  const std::size_t entries = std::min(exidx.size() / 8, max_entries);
  for (std::size_t i = 0; i < entries; ++i) {
    const auto first = word_at(t.exidx, static_cast<word>(exidx_at + 8 * i));
    if (!first) {
      __builtin_trap(); // inside the index by construction
    }
    const word fnstart = prel31(*first, static_cast<word>(exidx_at + 8 * i));
    for (const word pc : {fnstart, static_cast<word>(fnstart + 2)}) {
      const auto found = find_entry(t, pc);
      if (!found || !*found) {
        continue;
      }
      registers<arm> regs;
      for (std::size_t r = 0; r < arm::columns; ++r) {
        regs.value[r] = static_cast<word>(stack_at + 4 * r);
      }
      regs.pc = static_cast<word>(pc + 1);
      registers<arm> scratch = regs;
      (void)execute(t, **found, scratch, memory);
      std::size_t frames = 0;
      (void)e.backtrace(&count_frame, &frames, regs);
      if (frames > max_frames + 1) {
        __builtin_trap(); // the bound holds
      }
      control_block exception{};
      (void)e.search(exception, regs);
      (void)e.enclosing_function(pc);
    }
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 4) {
    return 0;
  }
  const auto* in = reinterpret_cast<const std::byte*>(data);
  const std::size_t exidx_length = std::min<std::size_t>(data[0] | (data[1] << 8), size - 4);
  const std::size_t extab_length =
      std::min<std::size_t>(data[2] | (data[3] << 8), size - 4 - exidx_length);
  // Each section in its own heap buffer of exactly its size, so a read past one is an
  // ASan report rather than a read of the next section's bytes.
  const std::vector<std::byte> exidx(in + 4, in + 4 + exidx_length);
  const std::vector<std::byte> extab(in + 4 + exidx_length, in + 4 + exidx_length + extab_length);
  const std::vector<std::byte> stack(in + 4 + exidx_length + extab_length, in + size);
  run(exidx, extab, stack);
  return 0;
}
