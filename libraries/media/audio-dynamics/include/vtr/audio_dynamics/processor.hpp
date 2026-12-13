// The dynamic band's execution: a processor bound to a prepared plan, a link layout and
// caller storage runs one interleaved binary64 frame at a time, in place.
//
// Per frame: each channel's band-pass output B feeds its group's mean power; each
// group's controller (control.hpp) gives a gain g in (0, 1]; each sample becomes
// x + (g - 1) B(x), and exactly x when g is 1. The band is reduced, never boosted; the
// poles never move.
//
// Lifecycle: unbound -> `bind` (all checks before any state changes, so a refused bind
// keeps the old binding) -> processing -> failed (sticky, every later `process` returns
// the same fault) -> `reset` (clears histories and the failure) or `unbind`. The plan,
// the layout's map and the workspace are borrowed and must outlive the binding; the
// processor itself is neither copyable nor movable, since stages hold its address.
// Single-threaded and synchronous; no allocation.
#pragma once
#include <array>
#include <vtr/audio_dynamics/prepare.hpp>
#include <vtr/audio_dynamics/workspace.hpp>

namespace vtr::audio_dynamics {
// A bound dynamic band (see the top of this file for the lifecycle).
class processor {
  // The borrowed plan; null while unbound.
  const prepared* plan_ = nullptr;
  // The bound layout (its map borrowed) and storage, trimmed to `requirements`.
  link_layout layout_{};
  workspace_view work_{};
  // The live controls and their ramp toward a `set_controls` target.
  control_ramp ramp_{};
  // Set by a failed `process`, cleared by `reset`; `fault_` is the failure, or
  // `unbound` when there is none.
  bool failed_ = false;
  fault fault_{error::unbound};
  // A memory region the processor uses, and whether it writes it (exclusive) or only
  // reads it (the plan and the map).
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
  // One frame in, one frame out: no lookahead or history the caller must supply.
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  // True when bound with exactly `channels` channels.
  bool bound(std::size_t channels) const noexcept { return plan_ && layout_.channels == channels; }
  // True when bound, not failed, every band history finite and every group's controller
  // state in its domain: `process` would run. A passive query; it changes nothing.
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
  // True when both are ready, neither is ramping, and they have the same rate, channel
  // and group counts, settings (with the live controls in place of the initial ones)
  // and channel-to-group mapping. Histories are not configuration and are not compared.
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
  // The sticky failure, or `{error::unbound}` when none.
  fault last_fault() const noexcept { return fault_; }
  controls current_controls() const noexcept { return ramp_.current(); }
  controls target_controls() const noexcept { return ramp_.target(); }
  std::uint32_t ramp_remaining() const noexcept { return ramp_.remaining(); }
  // Ramps the live controls to `target` over the plan's `ramp_frames()` frames.
  // `unbound` when unbound, the sticky fault's code when failed, `invalid_parameter`
  // for invalid controls.
  std::expected<void, error> set_controls(controls target) noexcept {
    if (!plan_)
      return std::unexpected(error::unbound);
    if (failed_)
      return std::unexpected(fault_.code);
    return ramp_.retarget(target, plan_->control().ramp_frames());
  }
  // True when [data, data + bytes) overlaps the processor, its plan, its map or its
  // workspace.
  bool aliases(const void* data, std::size_t bytes) const noexcept {
    for (const auto& v : regions())
      if (memory_overlaps(data, bytes, v.data, v.bytes))
        return true;
    return false;
  }
  // True when the two processors' regions overlap where either writes: sharing a plan or
  // a map is allowed, sharing any storage (or being the same processor) is not.
  bool conflicts(const processor& other) const noexcept {
    for (const auto& a : regions())
      for (const auto& b : other.regions())
        if ((a.exclusive || b.exclusive) && memory_overlaps(a.data, a.bytes, b.data, b.bytes))
          return true;
    return false;
  }
  // True when [p, p + n) overlaps a region the processor writes, or, when the caller
  // will write it (`exclusive`), any region the processor uses.
  bool conflicts_region(const void* p, std::size_t n, bool exclusive) const noexcept {
    for (const auto& r : regions())
      if ((exclusive || r.exclusive) && memory_overlaps(p, n, r.data, r.bytes))
        return true;
    return false;
  }
  // Binds to `plan`, `layout` and `work`, then resets. Refusals change nothing:
  // `invalid_groups` or `size_overflow` from `requirements`, `storage` for a short span,
  // `invalid_groups` for a malformed map (wrong length, an id out of range, an empty
  // group, or no map with more than one group), `alias` when any two of the processor,
  // the plan, the map and the spans overlap. The spans are trimmed to the sizes needed.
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
  // Clears the band histories and controller states, puts the live controls back to the
  // plan's initial ones with no ramp, and clears the failure. Keeps the binding.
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
  // Releases every borrow; the processor is as default-constructed.
  void unbind() noexcept {
    plan_ = nullptr;
    layout_ = {};
    work_ = {};
    ramp_ = {};
    failed_ = false;
    fault_ = {error::unbound};
  }
  // Synchronous one-frame admission; samples commit together, histories may advance on failure.
  // `frame` holds one sample per channel and is rewritten in place only on success.
  // Faults (all sticky): `unbound`, `malformed_frame` (wrong size), `alias` (the frame
  // overlaps the processor's regions), `nonfinite_input`, `invalid_state` (a history
  // not finite), `overflow`, or a controller error, each with its channel and group.
  // With `amount` 0 under `bypass_mode::freeze`, or a curve with no range or ratio 1,
  // the frame passes unchanged and the gains are set to 0 dB; the ramp still advances.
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
