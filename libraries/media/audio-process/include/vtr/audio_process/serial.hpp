#pragma once
#include <array>
#include <vtr/audio_process/cascade.hpp>

namespace vtr::audio_process {
// Fixed-length homogeneous borrowed stages; the cascade owns frame admission and
// publication. Failure can leave frame scratch/earlier stages advanced.
template <class Stage, std::size_t N>
class serial_stage {
  static_assert(N > 0);
  std::array<Stage, N> stages_;

public:
  struct fault_detail {
    std::size_t stage = 0;
    typename Stage::fault_detail cause{};
  };

private:
  fault_detail fault_{};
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
