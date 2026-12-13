#pragma once
#include "error.hpp"
#include <optional>
#include <type_traits>
#include <vtr/contour/dynamics.hpp>
namespace wav_app {
enum class origin {
  application,
  filter_bind,
  filter_process,
  dynamics_prepare,
  dynamics_bind,
  observer
};
struct failure {
  error code;
  origin source = origin::application;
  std::optional<vtr::audio_process::fault> filter{};
  std::optional<vtr::audio_dynamics::fault> dynamics{};
  std::optional<std::size_t> stage{};
  failure(error c) : code(c) {}
  friend bool operator==(const failure& f, error e) noexcept { return f.code == e; }
};
template <class Detail>
struct typed_render_failure : failure {
  std::optional<Detail> stage_detail{};
  using failure::failure;
  typed_render_failure(failure base) : failure(base) {}
};
template <class Stage>
using render_failure = std::conditional_t<
    vtr::audio_process::stage_contract<Stage>::detailed,
    typed_render_failure<typename vtr::audio_process::stage_contract<Stage>::detail>, failure>;
inline failure dynamics_failure(error code, origin source,
                                vtr::audio_dynamics::fault cause) noexcept {
  failure f{code};
  f.source = source;
  f.dynamics = cause;
  f.stage = 0;
  return f;
}
template <class Detail>
void attach(failure& f, const Detail& detail) noexcept {
  if constexpr (std::is_same_v<Detail, vtr::audio_dynamics::fault>) {
    f.dynamics = detail;
    f.stage = 0;
  } else if constexpr (requires {
                         detail.cause;
                         detail.stage;
                       }) {
    attach(f, detail.cause);
    f.stage = detail.stage;
  }
}
} // namespace wav_app
