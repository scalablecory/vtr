#pragma once
#include "error.hpp"
#include "settings.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace wav_app {
using namespace std::literals;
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
// The knobs of the enhancer, `bass_db`, `treble_db` and `hold`. The bit that `parse` keeps for
// the key, or 0 when the value is none.
inline unsigned listeners_knob(std::string_view key, std::string_view value,
                               settings& cfg) noexcept {
  double x = 0;
  if (key == "hold" ? value != "on" && value != "off" : !number(value, x))
    return 0;
  if (!cfg.listener)
    cfg.listener.emplace();
  if (key == "hold") {
    cfg.listener->hold = value == "on";
    return 1u << 27;
  }
  (key == "bass_db" ? cfg.listener->bass_db : cfg.listener->treble_db) = x;
  return key == "bass_db" ? 1u << 25 : 1u << 26;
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
    if (key == "bass_db" || key == "treble_db" || key == "hold") {
      flag = listeners_knob(key, value, cfg);
      if (flag == 0)
        return std::unexpected(error::config);
    } else if (key == "strength" || key == "bass" || key == "treble" || key == "gain_db") {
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
      const parameter parameters[]{
          {"dynamics_amount", &cfg.dynamics.amount},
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
          {"dynamics_relief_rise_ms", &cfg.dynamics.relief_rise_seconds, true},
          {"dynamics_relief_fall_ms", &cfg.dynamics.relief_fall_seconds, true},
          {"dynamics_control_ms", &cfg.dynamics.control_seconds, true},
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
  if (cfg.listener && (seen & (2 | 4))) // the same knobs twice
    return std::unexpected(error::config);
  if (cfg.listener && cfg.listener->hold) {
    constexpr unsigned any_dynamics = 0x3ffffu << 7;
    if (seen & any_dynamics) // two settings for the one band
      return std::unexpected(error::config);
    cfg.take(*cfg.listener);
  }
  if (!vtr::audio_dynamics::valid(cfg.dynamics))
    return std::unexpected(error::config);
  return cfg;
}
} // namespace wav_app
