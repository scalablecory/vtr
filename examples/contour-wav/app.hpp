#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/contour/dynamics.hpp>
#include <vtr/wav/wav.hpp>

namespace wav_app {
using namespace std::literals;
struct band {
  double frequency, q, db;
};
struct settings {
  vtr::contour::controls knobs{};
  double strength = 1, gain_db = 0;
  vtr::audio_sample::format output = vtr::audio_sample::format::float32;
  vtr::audio_sample::clipping clipping = vtr::audio_sample::clipping::reject;
  std::uint32_t tail_frames = 0;
  std::span<band> bands{};
  vtr::audio_dynamics::config dynamics{};
};
enum class error {
  config,
  read,
  write,
  truncated,
  malformed_wav,
  unsupported_rate,
  storage,
  design,
  process,
  conversion,
  size_overflow,
  trailing_data
};
inline std::string_view trim(std::string_view s) noexcept {
  const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
  while (!s.empty() && space(s.front()))
    s.remove_prefix(1);
  while (!s.empty() && space(s.back()))
    s.remove_suffix(1);
  return s;
}
inline bool number(std::string_view s, double& v) noexcept {
  s = trim(s);
  if (!s.empty() && s.front() == '+') {
    s.remove_prefix(1);
    if (s.empty() || s.front() == '+' || s.front() == '-')
      return false;
  }
  const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
  return r.ec == std::errc{} && r.ptr == s.data() + s.size() && vtr::fmath::isfinite(v);
}
// No allocation: caller provides band capacity. Scalar keys may occur once;
// repeated band=Hz,Q,dB lines append independently tunable parametric bands.
inline std::expected<settings, error> parse(std::string_view text, std::span<band> bands) noexcept {
  settings cfg;
  unsigned seen = 0;
  std::size_t count = 0;
  if (text.find('\0') != text.npos)
    return std::unexpected(error::config);
  while (!text.empty()) {
    auto end = text.find('\n');
    if (end == text.npos)
      end = text.size();
    auto line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    line = trim(line.substr(0, line.find('#')));
    if (line.empty())
      continue;
    const auto eq = line.find('=');
    if (eq == line.npos)
      return std::unexpected(error::config);
    const auto key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
    if (key == "band") {
      if (count == bands.size())
        return std::unexpected(error::storage);
      const auto a = value.find(','), b = a == value.npos ? a : value.find(',', a + 1);
      if (a == value.npos || b == value.npos ||
          !number(value.substr(0, a), bands[count].frequency) ||
          !number(value.substr(a + 1, b - a - 1), bands[count].q) ||
          !number(value.substr(b + 1), bands[count].db) || bands[count].frequency <= 0 ||
          bands[count].q <= 0 || vtr::fmath::fabs(bands[count].db) > 120)
        return std::unexpected(error::config);
      ++count;
      continue;
    }
    unsigned flag = 0;
    if (key == "strength" || key == "bass" || key == "treble" || key == "gain_db") {
      double x = 0;
      if (!number(value, x))
        return std::unexpected(error::config);
      if (key == "gain_db") {
        flag = 8;
        if (x < -120 || x > 60)
          return std::unexpected(error::config);
        cfg.gain_db = x;
      } else {
        if (x < 0 || x > 1)
          return std::unexpected(error::config);
        if (key == "strength") {
          flag = 1;
          cfg.strength = x;
        }
        if (key == "bass") {
          flag = 2;
          cfg.knobs.bass = x;
        }
        if (key == "treble") {
          flag = 4;
          cfg.knobs.treble = x;
        }
      }
    } else if (key == "tail_frames") {
      flag = 16;
      const auto r = std::from_chars(value.data(), value.data() + value.size(), cfg.tail_frames);
      if (r.ec != std::errc{} || r.ptr != value.data() + value.size())
        return std::unexpected(error::config);
    } else if (key == "clipping") {
      flag = 32;
      if (value == "reject")
        cfg.clipping = vtr::audio_sample::clipping::reject;
      else if (value == "hard")
        cfg.clipping = vtr::audio_sample::clipping::hard;
      else
        return std::unexpected(error::config);
    } else if (key == "output") {
      flag = 64;
      using f = vtr::audio_sample::format;
      if (value == "pcm8")
        cfg.output = f::pcm_u8;
      else if (value == "pcm16")
        cfg.output = f::pcm_s16;
      else if (value == "pcm24")
        cfg.output = f::pcm_s24;
      else if (value == "pcm32")
        cfg.output = f::pcm_s32;
      else if (value == "float32")
        cfg.output = f::float32;
      else if (value == "float64")
        cfg.output = f::float64;
      else
        return std::unexpected(error::config);
    } else if (key.starts_with("dynamics_")) {
      struct parameter {
        std::string_view key;
        double* value;
        bool milliseconds = false;
      };
      const parameter parameters[]{{"dynamics_amount", &cfg.dynamics.amount},
                                   {"dynamics_frequency_hz", &cfg.dynamics.frequency_hz},
                                   {"dynamics_q", &cfg.dynamics.q},
                                   {"dynamics_threshold_db", &cfg.dynamics.curve.threshold_db},
                                   {"dynamics_ratio", &cfg.dynamics.curve.ratio},
                                   {"dynamics_knee_db", &cfg.dynamics.curve.knee_db},
                                   {"dynamics_range_db", &cfg.dynamics.curve.range_db},
                                   {"dynamics_punch", &cfg.dynamics.punch_preserve},
                                   {"dynamics_fast_ms", &cfg.dynamics.fast_seconds, true},
                                   {"dynamics_body_ms", &cfg.dynamics.body_seconds, true},
                                   {"dynamics_engage_ms", &cfg.dynamics.engage_seconds, true},
                                   {"dynamics_recover_ms", &cfg.dynamics.recover_seconds, true},
                                   {"dynamics_onset_db", &cfg.dynamics.onset_db},
                                   {"dynamics_onset_width_db", &cfg.dynamics.onset_width_db},
                                   {"dynamics_floor_db", &cfg.dynamics.floor_db}};
      bool found = false;
      for (std::size_t i = 0; i < std::size(parameters); ++i)
        if (key == parameters[i].key) {
          double x = 0;
          if (!number(value, x))
            return std::unexpected(error::config);
          *parameters[i].value = parameters[i].milliseconds ? x * .001 : x;
          flag = 1u << (7 + i);
          found = true;
          break;
        }
      if (!found)
        return std::unexpected(error::config);
    } else
      return std::unexpected(error::config);
    if (seen & flag)
      return std::unexpected(error::config);
    seen |= flag;
  }
  cfg.bands = bands.first(count);
  if (!vtr::audio_dynamics::valid(cfg.dynamics))
    return std::unexpected(error::config);
  return cfg;
}
template <class Source>
std::expected<void, error> read_exact(Source& source, std::span<std::byte> bytes) {
  while (!bytes.empty()) {
    auto n = source.read(bytes);
    if (!n)
      return std::unexpected(error::read);
    if (!*n)
      return std::unexpected(error::truncated);
    if (*n > bytes.size())
      return std::unexpected(error::read);
    bytes = bytes.subspan(*n);
  }
  return {};
}
template <class Sink>
std::expected<void, error> write_all(Sink& sink, std::span<const std::byte> bytes) {
  while (!bytes.empty()) {
    auto n = sink.write(bytes);
    if (!n || !*n || *n > bytes.size())
      return std::unexpected(error::write);
    bytes = bytes.subspan(*n);
  }
  return {};
}
template <class Source>
std::expected<vtr::wav::reader, error> inspect(Source& source) {
  vtr::wav::reader reader;
  std::array<std::byte, 4096> scratch{};
  while (!reader.ready()) {
    auto window = std::span(scratch).first(reader.window());
    if (auto r = read_exact(source, window); !r)
      return std::unexpected(r.error());
    if (!reader.feed(window))
      return std::unexpected(error::malformed_wav);
  }
  return reader;
}
inline std::expected<std::size_t, error>
prepare(vtr::wav::description format, settings cfg,
        std::span<vtr::signal_filter::section_coefficients> sections) {
  if (cfg.bands.size() > std::numeric_limits<std::size_t>::max() - 4 ||
      sections.size() < cfg.bands.size() + 4)
    return std::unexpected(error::storage);
  const auto base = vtr::contour::prepare(format.sample_rate, cfg.knobs);
  if (!base)
    return std::unexpected(base.error() == vtr::contour::error::invalid_rate
                               ? error::unsupported_rate
                               : error::design);
  if (!vtr::audio_dynamics::prepare(format.sample_rate, cfg.dynamics))
    return std::unexpected(error::design);
  std::copy(base->begin(), base->end(), sections.begin());
  for (std::size_t i = 0; i < cfg.bands.size(); ++i) {
    const auto b = cfg.bands[i];
    auto co = vtr::filter_design::peaking(format.sample_rate, b.frequency, b.q, b.db);
    if (!co)
      return std::unexpected(error::design);
    sections[4 + i] = *co;
  }
  return 4 + cfg.bands.size();
}
struct workspace {
  std::span<vtr::signal_filter::section_state> states;
  std::span<double> scratch;
  std::span<float> samples;
  std::span<std::byte> bytes;
  std::span<vtr::signal_filter::section_state> dynamics_states{};
  std::span<vtr::audio_dynamics::group_state> dynamics_groups{};
  std::span<double> dynamics_bands{}, dynamics_energy{};
};
inline bool dynamics_enabled(settings cfg) noexcept {
  return cfg.dynamics.amount > 0 && cfg.strength > 0;
}
// Source is positioned at first audio byte. Fixed 256-frame working blocks,
// caller storage, partial I/O handling; same composition used by the file app
// and deterministic memory-source/sink tests. Zero-extension tail is explicit.
template <class Source, class Sink, class Stage = vtr::audio_process::no_stage>
std::expected<void, error>
render_with_stage(Source& source, Sink& sink, const vtr::wav::reader& reader, settings cfg,
                  std::span<const vtr::signal_filter::section_coefficients> sections,
                  workspace work, Stage stage = {}) {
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
  if (!filter.bind(sections, channels, work.states, work.scratch, cfg.strength,
                   vtr::fmath::pow(10, cfg.gain_db / 20), stage))
    return std::unexpected(error::process);
  if (auto r = write_all(sink, std::span(header).first(*written)); !r)
    return r;
  for (std::uint64_t at = 0; at < total;) {
    const bool real = at < real_frames;
    const auto frames =
        static_cast<std::size_t>(std::min<std::uint64_t>(256, (real ? real_frames : total) - at));
    auto samples = work.samples.first(frames * channels);
    if (real) {
      auto bytes = work.bytes.first(frames * in.frame_bytes());
      if (auto r = read_exact(source, bytes); !r)
        return r;
      if (!vtr::audio_sample::decode(in.encoding, bytes, samples))
        return std::unexpected(error::conversion);
    } else
      std::fill(samples.begin(), samples.end(), 0.f);
    const auto result = filter.process(samples, samples, frames);
    if (result.why == vtr::audio_process::reason::failed || result.produced != frames)
      return std::unexpected(error::process);
    auto bytes = work.bytes.first(frames * out.frame_bytes());
    if (!vtr::audio_sample::encode(out.encoding, samples, bytes, cfg.clipping))
      return std::unexpected(error::conversion);
    if (auto r = write_all(sink, bytes); !r)
      return r;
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
      return r;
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
      return r;
  }
  return {};
}
template <class Source, class Sink>
std::expected<void, error>
render(Source& source, Sink& sink, const vtr::wav::reader& reader, settings cfg,
       std::span<const vtr::signal_filter::section_coefficients> sections, workspace work) {
  if (!dynamics_enabled(cfg))
    return render_with_stage(source, sink, reader, cfg, sections, work);
  const auto plan = vtr::audio_dynamics::prepare(reader.info().sample_rate, cfg.dynamics);
  if (!plan)
    return std::unexpected(error::design);
  vtr::audio_dynamics::processor dynamics;
  if (!dynamics.bind(*plan, reader.info().channels, work.dynamics_states, work.dynamics_groups,
                     work.dynamics_bands, work.dynamics_energy))
    return std::unexpected(error::storage);
  return render_with_stage(source, sink, reader, cfg, sections, work,
                           vtr::contour::dynamics_stage{&dynamics});
}
} // namespace wav_app
