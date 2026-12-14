// rp1_i2c_test's and rp1_spi_test's shared pieces: a designware register model
// (vtr/designware/testing/) attached to the RP1 model as a block, its interrupt output as the
// block's MSI-X source, and the views designware::testing::drive runs a task through, so an
// interrupt-driven run polls only when an MSI arrived.
#pragma once

#include "fixture.hpp"

#include <cstdint>
#include <utility>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/rp1/testing/block_models.hpp>
#include <vtr/time/time.hpp>

namespace rp1_tests {

using vclock = vtr::designware::testing::vclock;

// A designware model as one RP1 block. The rig wires the model's on_irq to the block's
// source (rp1_model::set_source), as it shares the model's hook_ctx with its other hooks.
template <class M>
class dw_block final : public vtr::rp1::testing::block_device {
public:
  dw_block(M& m, model& rp1, vtr::rp1::block_id id) : m_(&m) { rp1.attach(id, *this); }
  dw_block(const dw_block&) = delete;
  dw_block& operator=(const dw_block&) = delete;
  std::uint32_t read(std::uint32_t off) noexcept override { return m_->read(off); }
  void write(std::uint32_t off, std::uint32_t value) noexcept override { m_->write(off, value); }

private:
  M* m_;
};

// drive()'s model side: the bus model's time, with irq() true while an MSI has come since
// the last poll (the rig routes only the block's source; msi_count() does not saturate).
template <class M>
struct msi_view {
  M* bus_model;
  model* rp1;
  vclock& clock;
  unsigned seen = 0;
  [[nodiscard]] bool irq() const { return rp1->msi_count() != seen; }
  [[nodiscard]] vtr::time::instant next_due() const { return bus_model->next_due(); }
  void advance_to(vtr::time::instant t) { bus_model->advance_to(t); }
};

// drive()'s driver side: the block's poll, noting the MSIs it has seen.
template <class B, class V>
struct msi_driver {
  B* block;
  V* view;
  bool poll() {
    view->seen = view->rp1->msi_count();
    return block->poll();
  }
  [[nodiscard]] vtr::time::instant next_due() const { return block->next_due(); }
};

// Runs `work` against `block` and its bus model (polled, or by MSI); true if it ended.
template <class B, class M>
bool run_on(B& block, M& bus_model, model& rp1, vtr::task<void> work, bool interrupts,
            vtr::designware::testing::run_stats* out_stats = nullptr) {
  msi_view<M> view{&bus_model, &rp1, bus_model.clock};
  view.seen = rp1.msi_count();
  msi_driver<B, msi_view<M>> driver{&block, &view};
  return vtr::designware::testing::drive(driver, view, std::move(work), interrupts, out_stats);
}

} // namespace rp1_tests
