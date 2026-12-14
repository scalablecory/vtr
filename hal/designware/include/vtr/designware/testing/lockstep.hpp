// Two register models in one virtual time, as drive.hpp's Model: a DMA engine and the
// peripheral its handshakes pace (axi_dmac_model with ssi_model or i2s_model, or a test's
// own peripheral). Each moves to the earlier of their next events in turn, so a FIFO the
// peripheral drains is refilled by the engine at the instant its request rises. Not for
// images.
//
// `A` and `B` have next_due(), advance_to() and irq(); `A` has the vclock `clock` both
// share, which the drivers read.
#pragma once

#include <vtr/designware/testing/vclock.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware::testing {

// Two models in lockstep (see the header comment). Both must outlive it.
template <class A, class B>
class lockstep {
public:
  lockstep(A& first, B& second) noexcept : clock(first.clock), a_(&first), b_(&second) {}
  [[nodiscard]] time::instant next_due() {
    const time::instant ta = a_->next_due(), tb = b_->next_due();
    return ta < tb ? ta : tb;
  }
  // Both models up to `until`, event by event; the step count bounds a model that never
  // lets time pass.
  void advance_to(time::instant until) {
    for (int guard = 0; guard < 1'000'000; ++guard) {
      time::instant t = next_due();
      if (t > until)
        break;
      if (t < clock.at)
        t = clock.at;
      a_->advance_to(t); // B's event at t may raise a request A answers at t: loop again
      b_->advance_to(t);
    }
    a_->advance_to(until);
    b_->advance_to(until);
  }
  [[nodiscard]] bool irq() const { return a_->irq() || b_->irq(); }

  vclock& clock; // A's

private:
  A* a_;
  B* b_;
};

} // namespace vtr::designware::testing
