// The idle wait on a synthetic timer, and the boot without the x2APIC or the TSC-deadline
// timer that having one allows. Both in this file: an image that links the wait links the
// fallback with it, and no other image links either.
#include <vtr/exec/interrupt.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/x86_64/local_apic.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {
namespace {

// Timer interrupts taken by this core, which its interrupt handler counts.
std::uint64_t timer_interrupts() noexcept {
  return __atomic_load_n(&x86_64::detail::this_core_block()->timer_interrupts, __ATOMIC_RELAXED);
}

} // namespace

idle_source::idle_source(const features& offered, synic& controller)
    : controller_(&controller), messages_(!offered.direct_timers),
      timer_(offered, x86_64::timer_vector) {
  if (messages_)
    controller_->enable_source(timer_source, x86_64::timer_vector);
}

idle_source::~idle_source() {
  if (messages_)
    controller_->mask_source(timer_source);
}

// The timer may fire at any point here, and its interrupt is then taken before the cli. The
// count, read first, shows that after the cli; otherwise the hlt would sleep past the
// deadline until some other interrupt. The slot is emptied after the count is read: an
// earlier timer's message that arrives later still has bumped the count, so the wait
// returns and the next one empties the slot, and no expiry finds it full while the core
// sleeps.
void idle_source::wait(time::instant deadline) noexcept {
  const std::uint64_t taken = timer_interrupts();
  if (messages_) {
    while (controller_->take(timer_source)) {
    }
  }
  if (deadline != time::instant::max())
    timer_.arm(timer_count(deadline));
  x86_64::cpu::cli();
  const auto* sink = static_cast<exec::interrupt_source*>(x86_64::detail::this_core_block()->sink);
  if (timer_interrupts() != taken || (sink != nullptr && sink->pending())) {
    x86_64::cpu::sti();
    return;
  }
  x86_64::cpu::sti_hlt();
}

} // namespace vtr::hyperv

namespace vtr::x86_64 {

extern "C" void vtr_local_apic_fallback(detail::core_block& core,
                                        std::uint32_t cpuid1_ecx) noexcept {
  const auto offered = hyperv::discover();
  // What idle_source needs. Checked here because nothing can wake this core without it.
  const char* lacks = nullptr;
  if (!offered)
    lacks = hyperv::describe(hyperv::error::not_hyperv);
  else if (!offered->has(hyperv::privilege::synthetic_timers))
    lacks = hyperv::describe(hyperv::error::no_synthetic_timers);
  else if (!offered->has(hyperv::privilege::synic))
    lacks = hyperv::describe(hyperv::error::no_synic);
  const bool x2apic = (cpuid1_ecx & cpuid1_x2apic) != 0;
  if (lacks != nullptr) {
    print("vtr: no timer: %s; %s\n",
          x2apic ? "CPU lacks the TSC-deadline timer" : "CPU lacks x2APIC", lacks);
    panic("no timer to replace the TSC-deadline timer");
  }
  setup_local_apic_without_timer(core, x2apic);
}

} // namespace vtr::x86_64
