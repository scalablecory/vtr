// The PLIC driver (plic.hpp).
#include <vtr/core/panic.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/riscv/plic.hpp>
#include <vtr/riscv/riscv.hpp>

namespace vtr::riscv::plic {
namespace {
std::uintptr_t base = 0;
unsigned context = 0;
std::uint16_t sources[max_sources]{};
unsigned source_count = 0, first_line = 0;
std::uint32_t empties = 0;

volatile std::uint32_t& reg(std::uintptr_t offset) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(base + offset);
}
std::uintptr_t enable_word(unsigned source) noexcept {
  return enable_offset + 0x80u * context + 4u * (source / 32u);
}
void set_enabled(unsigned source, bool on) noexcept {
  volatile std::uint32_t& w = reg(enable_word(source));
  const std::uint32_t bit = 1u << (source % 32u);
  w = on ? (w | bit) : (w & ~bit);
}
std::uintptr_t claim_register() noexcept {
  return context_offset + 0x1000u * context + claim_offset;
}

// Claims until the PLIC has nothing for the context: each source routed is masked,
// completed and raised as its line; one not routed is masked and completed (it would
// otherwise come back at once) and counted as an empty claim.
unsigned on_external(exec::interrupt_source* sink) noexcept {
  unsigned raised = 0;
  for (;;) {
    const std::uint32_t id = reg(claim_register());
    if (id == 0)
      break;
    set_enabled(id, false);
    reg(claim_register()) = id; // complete: the gateway takes the source again
    unsigned i = 0;
    while (i < source_count && sources[i] != id)
      ++i;
    if (i == source_count) {
      ++empties;
      continue;
    }
    ++raised;
    if (sink)
      sink->raise(first_line + i);
  }
  return raised;
}
} // namespace

void setup(const config& c) noexcept {
  if (c.sources.size() > max_sources ||
      c.first_line + c.sources.size() > exec::interrupt_source::max_lines)
    panic("plic: more sources than lines");
  for (const std::uint16_t s : c.sources)
    if (s == 0 || s > 1023)
      panic("plic: no such source");
  const std::uint32_t p = cpu::mask_interrupts();
  base = c.base;
  context = c.context;
  first_line = c.first_line;
  source_count = static_cast<unsigned>(c.sources.size());
  for (unsigned i = 0; i < source_count; ++i) {
    sources[i] = c.sources[i];
    reg(priority_offset + 4u * sources[i]) = 1;
    set_enabled(sources[i], true);
  }
  reg(context_offset + 0x1000u * context) = 0; // threshold: every priority above 0
  set_external_handler(&on_external);
  asm volatile("csrs mie, %0" ::"r"(mie_meie));
  cpu::fence();
  cpu::restore_interrupts(p);
}

void enable_line(unsigned line) noexcept {
  if (line < first_line || line - first_line >= source_count)
    return;
  const std::uint32_t p = cpu::mask_interrupts();
  set_enabled(sources[line - first_line], true);
  cpu::restore_interrupts(p);
}

unsigned lines() noexcept { return source_count; }
std::uint32_t empty_claims() noexcept { return empties; }

} // namespace vtr::riscv::plic
