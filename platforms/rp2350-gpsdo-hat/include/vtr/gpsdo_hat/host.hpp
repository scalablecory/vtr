// The host protocol (plan/adhoc/gpsdo-hat.md item F3; design/hardware/gpsdo-hat-protocol.md;
// the codec is vtr::hatproto, item L2): what the firmware tells the Pi each second.
//   binary channel (SPI0 slave)  `hello` once at start, an `epoch` frame every second
//   text (UART0)                 $PVTRT every second, $PVTRS every status_every seconds
//                                and on any change of mode, fix or alarms; $PVTRX every
//                                second in which the Pi's clock was counted
// Epoch offsets are against ensemble time: the ensemble's estimate of the OCXO against
// GNSS-steered time (measurement.hpp), so an edge's offset is its local time less that
// estimate. Labels: the receiver's GPS second count (from $PSTMUTC) as TAI seconds since
// 1970 (GPS time is TAI - 19 s, and its epoch 1980-01-06 is 315964800 s after 1970's).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include <vtr/fmath/fmath.hpp>
#include <vtr/gpsdo_hat/measurement.hpp>
#include <vtr/gpsdo_hat/outputs.hpp>
#include <vtr/gpsdo_hat/receiver.hpp>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/hatproto/text.hpp>

namespace vtr::gpsdo_hat {

inline constexpr std::int64_t tai_minus_gps_1970 = 315'964'800 + 19;

constexpr hatproto::mode host_mode(gpsdo::mode m) noexcept {
  switch (m) {
  case gpsdo::mode::warmup:
    return hatproto::mode::warm_up;
  case gpsdo::mode::acquire:
    return hatproto::mode::acquire;
  case gpsdo::mode::lock:
    return hatproto::mode::lock;
  case gpsdo::mode::holdover:
    return hatproto::mode::holdover;
  case gpsdo::mode::recovery:
    return hatproto::mode::recovery;
  }
  return hatproto::mode::warm_up;
}

// Seconds to scaled nanoseconds (2^-16 ns), saturated.
constexpr hatproto::scaled_ns to_scaled(double s) noexcept {
  const double v = s * 1e9 * 65536.0;
  if (!(v < 9.2e18))
    return INT64_MAX;
  if (!(v > -9.2e18))
    return INT64_MIN;
  return static_cast<hatproto::scaled_ns>(v);
}
constexpr std::uint64_t to_scaled_unsigned(double s) noexcept {
  const double v = s * 1e9 * 65536.0;
  return !(v > 0) ? 0 : (v < 1.8e19 ? static_cast<std::uint64_t>(v) : UINT64_MAX);
}
// A fractional frequency in 2^-64, saturated.
constexpr std::int64_t to_frac64(double y) noexcept {
  const double v = y * 18446744073709551616.0;
  if (!(v < 9.2e18))
    return INT64_MAX;
  if (!(v > -9.2e18))
    return INT64_MIN;
  return static_cast<std::int64_t>(v);
}

struct host_status {
  std::uint32_t alarms = 0; // hatproto::hat_alarm bits
  std::uint16_t receiver_resets = 0;
  std::optional<std::int32_t> ocxo_millicelsius;
  std::uint32_t coarse = 0, fine = 0;
};

struct host_counters {
  std::uint64_t epochs = 0, timing = 0, status = 0, pi_counts = 0;
  std::uint64_t format_errors = 0; // a message the codec refused (counted, not sent)
};

class host_link {
public:
  explicit host_link(std::uint32_t status_every, hatproto::version_triple firmware) noexcept
      : every_(status_every == 0 ? 1 : status_every), fw_(firmware) {}

  // The hello frame, sent once when the host channel opens.
  template <class Frame>
  void hello(Frame&& frame) noexcept {
    hatproto::hello h;
    h.firmware = fw_;
    h.capabilities = hatproto::capability::quantization;
    emit_frame(h, frame);
  }

  // Whether a sentence is sent, by its name (PVTRT, PVTRS or PVTRX), from the next second
  // on; all are at first. False for another name.
  bool send(std::string_view sentence, bool on) noexcept {
    bool* const which = sentence == "PVTRT"   ? &send_timing_
                        : sentence == "PVTRS" ? &send_status_
                        : sentence == "PVTRX" ? &send_pi_count_
                                              : nullptr;
    if (which != nullptr)
      *which = on;
    return which != nullptr;
  }

  // One second's messages. text(std::string_view) takes a sentence for the UART and
  // frame(std::span<const std::byte>) a frame for the binary channel.
  template <class Text, class Frame>
  void second(const second_report& r, const receiver_state& rx, const outputs_report& o,
              const host_status& st, Text&& text, Frame&& frame) noexcept {
    const double pe = r.time_phase();
    hatproto::epoch e;
    e.tai_seconds =
        rx.gps_seconds ? static_cast<std::int64_t>(*rx.gps_seconds) + tai_minus_gps_1970 : r.second;
    e.mode = host_mode(r.loop.m);
    std::optional<hatproto::scaled_ns> gnss, ocxo, ens;
    if (r.gnss.valid) {
      e.edges |= hatproto::edge::gnss;
      gnss = e.gnss_offset = to_scaled(r.gnss.phase - pe);
    }
    if (r.ocxo_pps) {
      e.edges |= hatproto::edge::ocxo;
      ocxo = e.ocxo_offset = to_scaled(r.ocxo_pps_offset - pe);
    }
    if (o.ensemble_edge) {
      e.edges |= hatproto::edge::ensemble;
      ens = e.ensemble_offset = to_scaled(o.ensemble_offset);
    }
    const double var = r.ensemble.covariance(0, 0);
    const std::uint64_t unc =
        to_scaled_unsigned(r.ensemble_valid && var > 0 ? fmath::sqrt(var) : r.loop.sigma_phase);
    e.time_sigma = unc;
    // The members: the OCXO (the local clock) against ensemble time.
    hatproto::member& m = e.members[e.member_count++];
    m.id = hatproto::member_id::ocxo;
    m.present = true;
    m.phase = to_scaled(pe);
    m.phase_sigma = unc;
    m.frequency = to_frac64(r.ensemble_valid ? r.ensemble.frequency : r.loop.frequency);
    const double fv = r.ensemble.covariance(1, 1);
    m.frequency_sigma = fv > 0 ? static_cast<std::uint64_t>(to_frac64(fmath::sqrt(fv))) : 0;
    m.weight = 0;
    emit_frame(e, frame);
    ++n_.epochs;

    hatproto::pvtrt t;
    t.time = utc_of(rx);
    t.mode = e.mode;
    t.gnss_offset = gnss;
    t.ocxo_offset = ocxo;
    t.ensemble_offset = ens;
    t.sigma = unc;
    if (send_timing_ && emit_text(t, text))
      ++n_.timing;

    if (r.pi_count && send_pi_count_) {
      const hatproto::pi_count at{static_cast<std::uint64_t>(r.pi_count->period), r.pi_count->frac};
      if (emit_text(hatproto::pvtrx{t.time, at}, text))
        ++n_.pi_counts;
    }

    hatproto::pvtrs s;
    s.mode = e.mode;
    s.fix = rx.fix >= 1 && rx.fix <= 3 ? rx.fix : 1;
    s.satellites = rx.satellites > 99 ? 99 : rx.satellites;
    s.receiver_resets = st.receiver_resets;
    s.ocxo_temperature_mc = st.ocxo_millicelsius;
    s.coarse = st.coarse;
    s.fine = st.fine;
    s.alarms = st.alarms | (r.gnss.valid ? 0u : hatproto::hat_alarm::no_gnss_pps);
    const bool changed =
        !sent_status_ || s.mode != last_.mode || s.fix != last_.fix || s.alarms != last_.alarms;
    if (send_status_ && (changed || r.second % every_ == 0)) {
      if (emit_text(s, text))
        ++n_.status;
      last_ = s;
      sent_status_ = true;
    }
  }

  [[nodiscard]] const host_counters& counters() const noexcept { return n_; }

private:
  static hatproto::utc_time utc_of(const receiver_state& rx) noexcept {
    hatproto::utc_time u;
    if (rx.date && rx.date->year >= 2000) {
      u.year = rx.date->year;
      u.month = rx.date->month;
      u.day = rx.date->day;
    }
    if (rx.time) {
      u.hour = rx.time->hour;
      u.minute = rx.time->minute;
      u.second = rx.time->second;
    }
    return u;
  }

  template <class M, class Frame>
  void emit_frame(const M& m, Frame& frame) noexcept {
    const auto n = hatproto::encode_frame(std::span<std::byte>(frame_buf_), seq_, m);
    if (!n) {
      ++n_.format_errors;
      return;
    }
    ++seq_;
    frame(std::span<const std::byte>(frame_buf_.data(), *n));
  }
  template <class T, class Text>
  bool emit_text(const T& t, Text& text) noexcept {
    const auto n = hatproto::format_sentence(std::span<char>(text_buf_), t);
    if (!n) {
      ++n_.format_errors;
      return false;
    }
    text(std::string_view(text_buf_.data(), *n));
    return true;
  }

  std::uint32_t every_;
  hatproto::version_triple fw_;
  std::uint16_t seq_ = 0;
  host_counters n_{};
  hatproto::pvtrs last_{};
  bool sent_status_ = false;
  bool send_timing_ = true, send_status_ = true, send_pi_count_ = true; // as the Pi asked
  // An epoch with one member is 43 + 38 bytes of payload; the frame adds 12.
  std::array<std::byte, 128> frame_buf_{};
  std::array<char, hatproto::max_sentence> text_buf_{};
};

} // namespace vtr::gpsdo_hat
