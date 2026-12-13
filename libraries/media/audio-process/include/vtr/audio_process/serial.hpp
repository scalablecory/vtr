// A wet stage made of N stages of one type run in order over each frame, for
// `basic_cascade` (its stage protocol is in cascade.hpp; this is a detailed stage).
#pragma once
#include <array>
#include <vtr/audio_process/cascade.hpp>

namespace vtr::audio_process {
// Fixed-length homogeneous borrowed stages; the cascade owns frame admission and
// publication. Failure can leave frame scratch/earlier stages advanced.
// Each child must be a detailed stage with `ready`, `same_configuration`,
// `conflicts_region`, and either `conflict_with(const Stage&)` returning an optional
// `fault_detail`, or `conflicts(const Stage&)` and `conflict_fault()`. Children hold
// their own borrows; they must outlive the cascade's binding.
template <class Stage, std::size_t N>
class serial_stage {
  static_assert(N > 0);
  std::array<Stage, N> stages_;

public:
  // A child's fault and its zero-based index; for a serial of serials, `cause` holds
  // the inner index in turn.
  struct fault_detail {
    std::size_t stage = 0;
    typename Stage::fault_detail cause{};
  };

private:
  // The detail of the last `process` failure; cleared by `reset`.
  fault_detail fault_{};
  // A's conflict with B as a child fault, or none: `conflict_with` when the child has
  // it, otherwise `conflicts` then `conflict_fault`.
  static std::optional<typename Stage::fault_detail> conflict_pair(const Stage& a,
                                                                   const Stage& b) noexcept {
    if constexpr (requires { a.conflict_with(b); })
      return a.conflict_with(b);
    else if (a.conflicts(b))
      return a.conflict_fault();
    return std::nullopt;
  }

public:
  explicit serial_stage(std::array<Stage, N> stages) : stages_(stages) {}
  serial_stage() = default;
  // Each child accepts `channels`, and no child conflicts with an earlier one (as the
  // children's predicate judges it); the first failure, with its index.
  std::expected<void, fault_detail> validate(std::size_t channels) const noexcept {
    for (std::size_t i = 0; i < N; ++i) {
      if (auto r = stages_[i].validate(channels); !r)
        return std::unexpected(fault_detail{i, r.error()});
      for (std::size_t j = 0; j < i; ++j)
        if (const auto cause = conflict_pair(stages_[i], stages_[j]))
          return std::unexpected(fault_detail{i, *cause});
    }
    return {};
  }
  // The first child whose memory [p, p + n) overlaps, with its fault, or none.
  std::optional<fault_detail> alias_fault(const void* p, std::size_t n) const noexcept {
    for (std::size_t i = 0; i < N; ++i)
      if (const auto f = stages_[i].alias_fault(p, n))
        return fault_detail{i, *f};
    return std::nullopt;
  }
  bool aliases(const void* p, std::size_t n) const noexcept {
    return alias_fault(p, n).has_value();
  }
  bool ready(std::size_t channels) const noexcept {
    for (const auto& s : stages_)
      if (!s.ready(channels))
        return false;
    return true;
  }
  bool same_configuration(const serial_stage& other) const noexcept {
    for (std::size_t i = 0; i < N; ++i)
      if (!stages_[i].same_configuration(other.stages_[i]))
        return false;
    return true;
  }
  bool conflicts(const serial_stage& other) const noexcept {
    return conflict_with(other).has_value();
  }
  // The first of this serial's children that conflicts with any child of `other`, by
  // the child's own predicate called one way (this child, the other's child), so it is
  // symmetric only if that predicate is; none when they can coexist.
  std::optional<fault_detail> conflict_with(const serial_stage& other) const noexcept {
    for (std::size_t i = 0; i < N; ++i)
      for (const auto& b : other.stages_)
        if (const auto cause = conflict_pair(stages_[i], b))
          return fault_detail{i, *cause};
    return std::nullopt;
  }
  bool conflicts_region(const void* p, std::size_t n, bool exclusive) const noexcept {
    for (const auto& s : stages_)
      if (s.conflicts_region(p, n, exclusive))
        return true;
    return false;
  }
  void reset() noexcept {
    for (auto& s : stages_)
      s.reset();
    fault_ = {};
  }
  fault_detail last_fault() const noexcept { return fault_; }
  // Runs the children in order on `frame`; on the first failure records its index and
  // detail and returns its fault (earlier children and the frame stay advanced).
  std::expected<void, fault> process(std::span<double> frame) noexcept {
    for (std::size_t i = 0; i < N; ++i) {
      const auto r = stages_[i].process(frame);
      if (!r) {
        fault_ = {i, stages_[i].last_fault()};
        return std::unexpected(r.error());
      }
    }
    return {};
  }
};
} // namespace vtr::audio_process
