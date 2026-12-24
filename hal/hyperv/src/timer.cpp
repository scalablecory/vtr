// The idle wait on a synthetic timer, and the boot without the x2APIC or the TSC-deadline
// timer that having one allows. Both in this file: an image that links the wait links the
// fallback with it, and no other image links either.
#include <vtr/exec/interrupt.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/x86_64/local_apic.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {

// The core's block keeps the armed tick, and may still hold that of an idle source before
// this one, whose timer this one's constructor stopped.
idle_source::idle_source(const features& offered, const reference_clock& clock, synic& controller)
    : clock_(&clock), controller_(&controller), messages_(!offered.direct_timers),
      timer_(offered, x86_64::timer_vector) {
  x86_64::detail::this_core_block()->timer_armed = 0;
  if (messages_)
    controller_->enable_source(timer_source, x86_64::timer_vector);
}

idle_source::~idle_source() {
  if (messages_)
    controller_->mask_source(timer_source);
  x86_64::detail::this_core_block()->timer_armed = 0; // timer_'s destructor stops it
}

// The timer may expire at any point here. Its interrupt, by vector or for its message, runs
// the handler that stores 0 for the armed tick, so after the cli shot_spent knows an expiry
// that was taken; otherwise the hlt would sleep past the deadline until some other
// interrupt. A tick that has passed without one does not count as armed either: a message
// that is late, or a clock that jumped ahead when the partition was restored.
//
// The slot is emptied before the timer is armed. A message that arrives after that brings
// its interrupt, so the wait returns and the next one empties the slot: no expiry finds it
// full while the core sleeps.
void idle_source::wait(time::instant deadline) noexcept {
  auto* const core = x86_64::detail::this_core_block();
  if (messages_) {
    while (controller_->take(timer_source)) {
    }
  }
  const bool timed = deadline != time::instant::max();
  if (timed)
    timer_.arm_by(core->timer_armed, deadline, clock_->ticks());
  x86_64::cpu::cli();
  const auto* sink = static_cast<exec::interrupt_source*>(core->sink);
  if ((timed && x86_64::shot_spent(core->timer_armed, clock_->ticks())) ||
      (sink != nullptr && sink->pending())) {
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
