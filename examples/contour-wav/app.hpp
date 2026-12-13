#pragma once
#include "io.hpp"
#include "prepare.hpp"
namespace wav_app {
struct no_observer {};
struct workspace {
  std::span<vtr::signal_filter::section_state> states;
  std::span<double> scratch;
  std::span<float> samples;
  std::span<std::byte> bytes;
  std::span<vtr::signal_filter::section_state> dynamics_states{};
  std::span<vtr::audio_dynamics::group_state> dynamics_groups{};
  std::span<double> dynamics_bands{}, dynamics_energy{};
  std::span<vtr::audio_dynamics::group_geometry> dynamics_links{};
};
inline bool dynamics_enabled(settings cfg) noexcept {
  return cfg.dynamics.amount > 0 && cfg.strength > 0;
}
// Source is positioned at first audio byte. Fixed 256-frame working blocks,
// caller storage, partial I/O handling; same composition used by the file app
// and deterministic memory-source/sink tests. Zero-extension tail is explicit.
template <class Source, class Sink, class Stage = vtr::audio_process::no_stage,
          class Observer = no_observer>
std::expected<void, render_failure<Stage>>
render_with_stage(Source& source, Sink& sink, const vtr::wav::reader& reader, settings cfg,
                  std::span<const vtr::signal_filter::section_coefficients> sections,
                  workspace work, Stage stage = {}, Observer observer = {}) {
  const auto in = reader.info();
  auto out = in;
  out.encoding = cfg.output;
  const auto channels = in.channels;
  if (!reader.ready() || !channels || work.samples.size() < 256u * channels ||
      work.bytes.size() < 256u * channels * 8)
    return std::unexpected(error::storage);
  const std::uint64_t real_frames = reader.data_bytes() / in.frame_bytes();
  const auto total = real_frames + cfg.tail_frames;
  std::array<std::byte, 80> header{};
  auto written = vtr::wav::write_header(out, total, header);
  if (!written)
    return std::unexpected(error::size_overflow);
  vtr::audio_process::basic_cascade<Stage> filter;
  if (const auto r = filter.bind(sections, channels, {work.states, work.scratch}, cfg.strength,
                                 vtr::fmath::pow(10, cfg.gain_db / 20), stage);
      !r) {
    render_failure<Stage> f{error::process};
    f.source = origin::filter_bind;
    if constexpr (vtr::audio_process::stage_contract<Stage>::detailed) {
      f.filter = vtr::audio_process::fault{r.error().code};
      f.stage_detail = r.error().stage_detail;
      if (r.error().stage_detail)
        attach(f, *r.error().stage_detail);
    } else
      f.filter = vtr::audio_process::fault{r.error()};
    return std::unexpected(f);
  }
  if (auto r = write_all(sink, std::span(header).first(*written)); !r)
    return std::unexpected(r.error());
  for (std::uint64_t at = 0; at < total;) {
    const bool real = at < real_frames;
    const auto frames =
        static_cast<std::size_t>(std::min<std::uint64_t>(256, (real ? real_frames : total) - at));
    auto samples = work.samples.first(frames * channels);
    if (real) {
      auto bytes = work.bytes.first(frames * in.frame_bytes());
      if (auto r = read_exact(source, bytes); !r)
        return std::unexpected(r.error());
      if (!vtr::audio_sample::decode(in.encoding, bytes, samples))
        return std::unexpected(error::conversion);
    } else
      std::fill(samples.begin(), samples.end(), 0.f);
    const auto result = filter.process(samples, samples, frames);
    if (result.why == vtr::audio_process::reason::failed || result.produced != frames) {
      render_failure<Stage> f{error::process};
      f.source = origin::filter_process;
      f.filter = result.detail;
      if constexpr (vtr::audio_process::stage_contract<Stage>::detailed) {
        f.stage_detail = result.stage_detail;
        if (result.stage_detail)
          attach(f, *result.stage_detail);
      }
      return std::unexpected(f);
    }
    if constexpr (!std::is_same_v<Observer, no_observer>) {
      if (auto observed = observer(samples); !observed)
        return std::unexpected(observed.error());
    }
    auto bytes = work.bytes.first(frames * out.frame_bytes());
    if (!vtr::audio_sample::encode(out.encoding, samples, bytes, cfg.clipping))
      return std::unexpected(error::conversion);
    if (auto r = write_all(sink, bytes); !r)
      return std::unexpected(r.error());
    at += frames;
  }
  // Consume declared data pad and metadata; reject truncated RIFF and extra
  // bytes beyond its declared extent. Metadata is intentionally not copied.
  auto trailer = reader;
  if (!trailer.resume_after_data())
    return std::unexpected(error::malformed_wav);
  while (!trailer.complete()) {
    const auto n = std::min(trailer.window(), work.bytes.size());
    if (auto r = read_exact(source, work.bytes.first(n)); !r)
      return std::unexpected(r.error());
    if (!trailer.feed(work.bytes.first(n)))
      return std::unexpected(error::malformed_wav);
  }
  auto eof = source.read(work.bytes.first(1));
  if (!eof)
    return std::unexpected(error::read);
  if (*eof)
    return std::unexpected(error::trailing_data);
  if ((total * out.frame_bytes()) & 1u) {
    const std::byte pad{};
    if (auto r = write_all(sink, std::span(&pad, 1)); !r)
      return std::unexpected(r.error());
  }
  return {};
}
template <class Source, class Sink, class Observer = no_observer>
std::expected<void, failure>
render(Source& source, Sink& sink, const vtr::wav::reader& reader, settings cfg,
       std::span<const vtr::signal_filter::section_coefficients> sections, workspace work,
       Observer observer = {}) {
  if (!dynamics_enabled(cfg))
    return render_with_stage(source, sink, reader, cfg, sections, work,
                             vtr::audio_process::no_stage{}, observer);
  const auto plan = vtr::audio_dynamics::prepare(reader.info().sample_rate, cfg.dynamics);
  if (!plan)
    return std::unexpected(
        dynamics_failure(error::design, origin::dynamics_prepare, {plan.error()}));
  vtr::audio_dynamics::processor dynamics;
  if (const auto r = dynamics.bind(*plan, {reader.info().channels},
                                   {.band_states = work.dynamics_states,
                                    .controls = work.dynamics_groups,
                                    .links = work.dynamics_links,
                                    .bands = work.dynamics_bands,
                                    .energy = work.dynamics_energy});
      !r)
    return std::unexpected(dynamics_failure(error::storage, origin::dynamics_bind, {r.error()}));
  return render_with_stage(source, sink, reader, cfg, sections, work,
                           vtr::contour::dynamics_stage{&dynamics}, observer);
}
} // namespace wav_app
