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

// Claims until the PLIC has nothing for the context. A source routed stays claimed (its
// gateway forwards nothing more from it) and is raised as its line; enable_line completes
// it once the driver serviced the device. One not routed is completed and then masked:
// a completion must name an enabled source, or the PLIC ignores it (specification 1.0.0,
// "Interrupt Completion"; review RV-2). Enable bits of routed sources never change.
// Bounded (detail::claim_all): a claim register that never reads 0 is fatal, not a core
// held in the trap for good (review P9R-15).
unsigned on_external(exec::interrupt_sink* sink) noexcept {
  unsigned raised = 0;
  const bool drained =
      detail::claim_all([] { return static_cast<std::uint32_t>(reg(claim_register())); },
                        [&](std::uint32_t id) {
                          unsigned i = 0;
                          while (i < source_count && sources[i] != id)
                            ++i;
                          if (i == source_count) {
                            reg(claim_register()) = id;
                            set_enabled(id, false);
                            ++empties;
                            return;
                          }
                          ++raised;
                          if (sink) // (setup requires one; cleared later, the source stays held)
                            sink->raise(first_line + i);
                        });
  if (!drained)
    panic("plic: the claim register never reads 0 (more claims than sources)");
  return raised;
}
} // namespace

void setup(interrupt_source& sink, const config& c) noexcept {
  if (c.sources.size() > max_sources ||
      c.first_line + c.sources.size() > interrupt_source::max_lines)
    panic("plic: more sources than lines");
  for (const std::uint16_t s : c.sources)
    if (s == 0 || s > 1023)
      panic("plic: no such source");
  // Device lines follow the software lines (riscv.hpp), and a source that fired before a
  // sink existed would be held with no waiter to complete it (review RV-7).
  if (c.first_line < soft_lines{}.lines())
    panic("plic: device lines overlap the software lines");
  if (interrupt_sink() != &sink)
    panic("plic: set the interrupt sink first");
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
  // Completes the claim the handler left open: the gateway forwards the source again. One
  // store, so no masking. A wait that is the line's first completes a claim that nobody
  // made: the PLIC does not compare the ID with the last claim's ("Interrupt Completion").
  reg(claim_register()) = sources[line - first_line];
  cpu::fence();
}

unsigned lines() noexcept { return source_count; }
std::uint32_t empty_claims() noexcept { return empties; }

} // namespace vtr::riscv::plic
