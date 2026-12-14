// Fuzzes the unwinder on table bytes and a stack it does not trust: every record of an
// .eh_frame parsed, the row computed at the start, middle and end of each FDE, the
// .eh_frame_hdr search, and a walk from each FDE over a stack image, on the architecture
// the first byte picks. Every load goes through bounded_memory, so nothing outside the
// input is read; the bounds (expression and rule stacks, frames) end every loop.
//
// Input: arch (1 byte: 0 x86-64, 1 AArch64, 2 RV32), .eh_frame length (2 bytes LE),
// .eh_frame_hdr length (2 bytes LE), then the .eh_frame, the .eh_frame_hdr and the stack.
// Seeds: fuzz/corpus/, from fuzz/seeds.py.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <vtr/unwind/frame.hpp>

using namespace vtr::unwind;

namespace {

constexpr std::size_t max_records = 64;
constexpr std::size_t max_steps = 64;

template <class Arch>
void run(std::span<const std::byte> frame_bytes, std::span<const std::byte> hdr_bytes,
         std::span<const std::byte> stack_bytes) {
  using word = typename Arch::word;
  constexpr word frame_at = 0x10000;
  constexpr word hdr_at = 0x8000;
  constexpr word stack_at = 0x20000;
  const tables<word> tabs{{hdr_bytes, hdr_at}, {frame_bytes, frame_at}};
  const tables<word> scan{{}, {frame_bytes, frame_at}};
  const bounded_memory<word> memory{{stack_bytes, stack_at}};

  std::size_t offset = 0;
  for (std::size_t n = 0; n < max_records && offset < frame_bytes.size(); ++n) {
    const auto rec = read_record(tabs.eh_frame, offset);
    if (!rec || rec->terminator) {
      break;
    }
    offset = rec->end;
    if (rec->id == 0) {
      (void)parse_cie(tabs.eh_frame, rec->offset, memory);
      continue;
    }
    const auto f = parse_fde(tabs.eh_frame, rec->offset, memory);
    if (!f) {
      continue;
    }
    const word span = static_cast<word>(f->pc_end - f->pc_begin);
    for (const word pc : {f->pc_begin, static_cast<word>(f->pc_begin + span / 2),
                          static_cast<word>(f->pc_end - 1)}) {
      if (pc < f->pc_begin || pc >= f->pc_end) {
        continue;
      }
      (void)compute_row<Arch>(tabs.eh_frame, *f, pc, memory);
      const auto found = find_fde(tabs, pc, memory);
      const auto scanned = find_fde(scan, pc, memory);
      // A pc the record covers is found by the scan (an earlier record may cover it too).
      if (!scanned && scanned.error() == error::no_entry) {
        __builtin_trap();
      }
      (void)found;
    }
    // A walk from inside this FDE over the stack image.
    registers<Arch> regs;
    for (std::size_t i = 0; i < Arch::columns; ++i) {
      regs.value[i] = static_cast<word>(stack_at + i * sizeof(word));
    }
    regs.pc = static_cast<word>(f->pc_begin + 1);
    cursor<Arch, bounded_memory<word>> c(tabs, memory, regs);
    for (std::size_t step = 0; step < max_steps; ++step) {
      const auto located = c.locate();
      if (!located || !*located || !c.step()) {
        break;
      }
    }
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 5) {
    return 0;
  }
  const auto* in = reinterpret_cast<const std::byte*>(data);
  const std::size_t frame_length = std::min<std::size_t>(data[1] | (data[2] << 8), size - 5);
  const std::size_t hdr_length =
      std::min<std::size_t>(data[3] | (data[4] << 8), size - 5 - frame_length);
  // Each section in its own heap buffer of exactly its size, so a read past one is an
  // ASan report rather than a read of the next section's bytes.
  const std::vector<std::byte> frame_bytes(in + 5, in + 5 + frame_length);
  const std::vector<std::byte> hdr_bytes(in + 5 + frame_length, in + 5 + frame_length + hdr_length);
  const std::vector<std::byte> stack_bytes(in + 5 + frame_length + hdr_length, in + size);
  switch (data[0] % 3) {
  case 0:
    run<x86_64>(frame_bytes, hdr_bytes, stack_bytes);
    break;
  case 1:
    run<aarch64>(frame_bytes, hdr_bytes, stack_bytes);
    break;
  default:
    run<riscv32>(frame_bytes, hdr_bytes, stack_bytes);
    break;
  }
  return 0;
}
