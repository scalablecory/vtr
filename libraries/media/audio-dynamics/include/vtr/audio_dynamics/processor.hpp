#pragma once
#include <array>
#include <vtr/audio_dynamics/prepare.hpp>
#include <vtr/audio_dynamics/workspace.hpp>

namespace vtr::audio_dynamics {
class processor {
  const prepared* plan_ = nullptr;
  link_layout layout_{};
  workspace_view work_{};
  control_ramp ramp_{};
  bool failed_ = false;
  fault fault_{error::unbound};
  struct region {
    const void* data;
    std::size_t bytes;
    bool exclusive;
  };
  std::array<region, 8> regions() const noexcept {
    return {{{this, sizeof(*this), true},
             {plan_, plan_ ? sizeof(prepared) : 0, false},
             {layout_.map.data(), layout_.map.size_bytes(), false},
             {work_.band_states.data(), work_.band_states.size_bytes(), true},
             {work_.controls.data(), work_.controls.size_bytes(), true},
             {work_.links.data(), work_.links.size_bytes(), true},
             {work_.bands.data(), work_.bands.size_bytes(), true},
             {work_.energy.data(), work_.energy.size_bytes(), true}}};
  }
  std::size_t group(std::size_t c) const noexcept {
    return layout_.map.empty() ? 0 : layout_.map[c];
  }

public:
  processor() = default;
  processor(const processor&) = delete;
  processor& operator=(const processor&) = delete;
  processor(processor&&) = delete;
  processor& operator=(processor&&) = delete;
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  bool bound(std::size_t channels) const noexcept { return plan_ && layout_.channels == channels; }
  bool ready() const noexcept {
    if (!plan_ || failed_)
      return false;
    for (const auto& s : work_.band_states)
      if (!fmath::isfinite(s.z1) || !fmath::isfinite(s.z2))
        return false;
    for (std::size_t g = 0; g < layout_.groups; ++g)
      if (!controller::evaluate(plan_->control(), work_.controls[g], 0, ramp_.current()))
        return false;
    return true;
  }
  bool same_configuration(const processor& other) const noexcept {
    if (!ready() || !other.ready() || ramp_remaining() || other.ramp_remaining() ||
        layout_.channels != other.layout_.channels || layout_.groups != other.layout_.groups ||
        plan_->sample_rate() != other.plan_->sample_rate())
      return false;
    auto a = plan_->settings(), b = other.plan_->settings();
    a.amount = current_controls().amount;
    a.punch_preserve = current_controls().punch_preserve;
    b.amount = other.current_controls().amount;
    b.punch_preserve = other.current_controls().punch_preserve;
    if (a != b)
      return false;
    for (std::size_t c = 0; c < layout_.channels; ++c)
      if (group(c) != other.group(c))
        return false;
    return true;
  }
  fault last_fault() const noexcept { return fault_; }
  controls current_controls() const noexcept { return ramp_.current(); }
  controls target_controls() const noexcept { return ramp_.target(); }
  std::uint32_t ramp_remaining() const noexcept { return ramp_.remaining(); }
  std::expected<void, error> set_controls(controls target) noexcept {
    if (!plan_)
      return std::unexpected(error::unbound);
    if (failed_)
      return std::unexpected(fault_.code);
    return ramp_.retarget(target, plan_->control().ramp_frames());
  }
  bool aliases(const void* data, std::size_t bytes) const noexcept {
    for (const auto& v : regions())
      if (memory_overlaps(data, bytes, v.data, v.bytes))
        return true;
    return false;
  }
  bool conflicts(const processor& other) const noexcept {
    for (const auto& a : regions())
      for (const auto& b : other.regions())
        if ((a.exclusive || b.exclusive) && memory_overlaps(a.data, a.bytes, b.data, b.bytes))
          return true;
    return false;
  }
  bool conflicts_region(const void* p, std::size_t n, bool exclusive) const noexcept {
    for (const auto& r : regions())
      if ((exclusive || r.exclusive) && memory_overlaps(p, n, r.data, r.bytes))
        return true;
    return false;
  }
  std::expected<void, error> bind(const prepared& plan, link_layout layout,
                                  workspace_view work) noexcept {
    const auto size = requirements(layout.channels, layout.groups);
    if (!size)
      return std::unexpected(size.error());
    if (work.band_states.size() < size->band_states || work.controls.size() < size->groups ||
        work.links.size() < size->link_groups || work.bands.size() < size->band_scratch ||
        work.energy.size() < size->energy_scratch)
      return std::unexpected(error::storage);
    if ((!layout.map.empty() && layout.map.size() != layout.channels) ||
        (layout.map.empty() && layout.groups != 1))
      return std::unexpected(error::invalid_groups);
    for (auto id : layout.map)
      if (id >= layout.groups)
        return std::unexpected(error::invalid_groups);
    for (std::size_t g = 0; g < layout.groups; ++g)
      if (!layout.map.empty() &&
          std::find(layout.map.begin(), layout.map.end(), g) == layout.map.end())
        return std::unexpected(error::invalid_groups);
    work.band_states = work.band_states.first(size->band_states);
    work.controls = work.controls.first(size->groups);
    work.links = work.links.first(size->link_groups);
    work.bands = work.bands.first(size->band_scratch);
    work.energy = work.energy.first(size->energy_scratch);
    const std::array<region, 8> views{
        {{this, sizeof(*this), true},
         {&plan, sizeof(plan), false},
         {layout.map.data(), layout.map.size_bytes(), false},
         {work.band_states.data(), work.band_states.size_bytes(), true},
         {work.controls.data(), work.controls.size_bytes(), true},
         {work.links.data(), work.links.size_bytes(), true},
         {work.bands.data(), work.bands.size_bytes(), true},
         {work.energy.data(), work.energy.size_bytes(), true}}};
    for (std::size_t i = 0; i < views.size(); ++i)
      for (std::size_t j = i + 1; j < views.size(); ++j)
        if (memory_overlaps(views[i].data, views[i].bytes, views[j].data, views[j].bytes))
          return std::unexpected(error::alias);
    // All rejection paths precede initialization, preserving an old excited binding.
    plan_ = &plan;
    layout_ = layout;
    work_ = work;
    std::fill(work_.links.begin(), work_.links.end(), group_geometry{});
    for (std::size_t c = 0; c < layout_.channels; ++c)
      ++work_.links[group(c)].members;
    for (auto& g : work_.links)
      g.weight = 1. / static_cast<double>(g.members);
    reset();
    return {};
  }
  void reset() noexcept {
    std::fill(work_.band_states.begin(), work_.band_states.end(), signal_filter::section_state{});
    std::fill(work_.controls.begin(), work_.controls.end(), group_state{});
    if (plan_) {
      const auto restored =
          ramp_.reset({plan_->settings().amount, plan_->settings().punch_preserve});
      (void)restored; // Prepared initial controls are validated and immutable.
    }
    failed_ = false;
    fault_ = {error::unbound};
  }
  void unbind() noexcept {
    plan_ = nullptr;
    layout_ = {};
    work_ = {};
    ramp_ = {};
    failed_ = false;
    fault_ = {error::unbound};
  }
  // Synchronous one-frame admission; samples commit together, histories may advance on failure.
  std::expected<void, fault> process(std::span<double> frame) noexcept {
    auto fail = [&](fault f) -> std::expected<void, fault> {
      failed_ = true;
      fault_ = f;
      return std::unexpected(f);
    };
    if (failed_)
      return std::unexpected(fault_);
    if (!plan_)
      return fail({error::unbound});
    if (frame.size() != layout_.channels)
      return fail({error::malformed_frame});
    if (aliases(frame.data(), frame.size_bytes()))
      return fail({error::alias});
    for (std::size_t c = 0; c < layout_.channels; ++c)
      if (!fmath::isfinite(frame[c]))
        return fail({error::nonfinite_input, c, group(c)});
    ramp_.advance(); // Punch-only updates still finish when wet arithmetic is bypassed.
    const auto control = ramp_.current();
    const auto& cfg = plan_->settings();
    if ((control.amount == 0 && cfg.bypass == bypass_mode::freeze) || cfg.curve.range_db == 0 ||
        cfg.curve.ratio == 1) {
      for (auto& g : work_.controls)
        g.gain_db = 0;
      return {};
    }
    std::fill(work_.energy.begin(), work_.energy.end(), 0.);
    for (std::size_t c = 0; c < layout_.channels; ++c) {
      auto& state = work_.band_states[c];
      if (!fmath::isfinite(state.z1) || !fmath::isfinite(state.z2))
        return fail({error::invalid_state, c, group(c)});
      const auto next = signal_filter::evaluate(plan_->coefficients(), state, frame[c]);
      if (!signal_filter::finite(next))
        return fail({error::overflow, c, group(c)});
      state = next.next;
      work_.bands[c] = next.output;
      const auto g = group(c);
      const double power = next.output * next.output;
      if (!fmath::isfinite(power))
        return fail({error::overflow, c, g});
      work_.energy[g] += power * work_.links[g].weight;
      if (!fmath::isfinite(work_.energy[g]))
        return fail({error::overflow, c, g});
    }
    for (std::size_t g = 0; g < layout_.groups; ++g) {
      const auto next =
          controller::evaluate(plan_->control(), work_.controls[g], work_.energy[g], control);
      if (!next)
        return fail({next.error(), 0, g});
      work_.controls[g] = *next;
      const auto gain = gain_curve::linear(next->gain_db);
      if (!gain)
        return fail({error::overflow, 0, g});
      work_.energy[g] = *gain;
    }
    for (std::size_t c = 0; c < layout_.channels; ++c) {
      const double g = work_.energy[group(c)];
      work_.bands[c] = g == 1 ? frame[c] : frame[c] + (g - 1) * work_.bands[c];
      if (!fmath::isfinite(work_.bands[c]))
        return fail({error::overflow, c, group(c)});
    }
    std::copy(work_.bands.begin(), work_.bands.end(), frame.begin());
    return {};
  }
};
} // namespace vtr::audio_dynamics
