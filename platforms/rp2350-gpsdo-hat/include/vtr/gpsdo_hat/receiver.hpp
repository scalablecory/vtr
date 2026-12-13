// The receiver's protocol on its UART (plan/adhoc/gpsdo-hat.md item F3): the LC99T's
// NMEA stream framed and the sentences the loop needs decoded (vtr::nmea, item L1).
//   $PSTMPPSDATA  the PPS manager's data of one pulse: PPS_Valid, the fix, the satellites
//                 used, GPS-UTC, and the quantization error the loop corrects the edge by
//   $PSTMUTC      the time of day and the GPS second count (from 1980-01-06, no leap
//                 seconds), which label the host's epochs
// Every other sentence is framed and counted, not decoded. Bytes arrive in any chunks.
//
// Assumptions until the bench (the plan's L1 and L8 notes): the qErr of a $PSTMPPSDATA
// applies to the pulse that came just before it, and adding it to the edge's time corrects
// the edge (clocksim's convention).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include <vtr/nmea/framer.hpp>
#include <vtr/nmea/pstm.hpp>

namespace vtr::gpsdo_hat {

struct receiver_state {
  bool pps_valid = false;
  std::uint8_t fix = 1; // as GSA: 1 none, 2 2D, 3 3D
  std::uint8_t satellites = 0;
  std::optional<std::int32_t> leap_seconds; // GPS minus UTC
  std::optional<std::uint64_t> gps_seconds; // the last $PSTMUTC's count since 1980-01-06
  std::optional<nmea::utc_time> time;
  std::optional<nmea::civil_date> date;
};

struct receiver_counters {
  std::uint64_t sentences = 0;
  std::uint64_t rejected = 0;  // the framer's rejections (checksum, length, characters)
  std::uint64_t undecoded = 0; // a $PSTMPPSDATA or $PSTMUTC whose fields did not decode
  std::uint64_t ppsdata = 0;   // decoded $PSTMPPSDATA
  std::uint64_t qerr = 0;      // ... with a valid pulse and a quantization error
  std::uint64_t unclaimed = 0; // a qErr replaced before the loop took it
};

class receiver_link {
public:
  // Bytes from the receiver's UART.
  void feed(std::span<const std::uint8_t> in) noexcept {
    while (!in.empty()) {
      const nmea::feed_result r = framer_.feed(in);
      in = in.subspan(r.consumed);
      if (r.what == nmea::event::need_more)
        break; // it consumes everything it does not end a sentence in
      if (r.what == nmea::event::sentence)
        sentence(framer_.current());
      else if (r.what == nmea::event::rejected)
        ++n_.rejected;
    }
  }

  // The quantization error reported since the last call, s, if a valid pulse's was.
  std::optional<double> take_qerr() noexcept {
    const std::optional<double> q = qerr_;
    qerr_.reset();
    return q;
  }

  [[nodiscard]] const receiver_state& state() const noexcept { return st_; }
  [[nodiscard]] const receiver_counters& counters() const noexcept { return n_; }
  // Drops a partial sentence (a UART error, the receiver reset).
  void reset() noexcept { framer_.reset(); }

private:
  void sentence(const nmea::sentence& s) noexcept {
    ++n_.sentences;
    const auto p = nmea::parse(s);
    if (!p)
      return;
    if (nmea::is_proprietary(*p, "STM", "PPSDATA")) {
      const auto d = nmea::decode_pstm_ppsdata(*p);
      if (!d) {
        ++n_.undecoded;
        return;
      }
      ++n_.ppsdata;
      st_.pps_valid = d->pps_valid.value_or(0) == 1;
      if (d->fix_status)
        st_.fix = *d->fix_status == 3 ? 3 : 1;
      if (d->used_satellites)
        st_.satellites = *d->used_satellites;
      if (d->gps_utc_delta_s)
        st_.leap_seconds = *d->gps_utc_delta_s;
      if (st_.pps_valid && d->quantization_error_s) {
        // Femtoseconds, exactly from the decimal, then seconds.
        const auto fs = d->quantization_error_s->at_scale(15);
        if (fs && *fs > -1'000'000'000 && *fs < 1'000'000'000) { // within 1 us
          if (qerr_)
            ++n_.unclaimed;
          qerr_ = static_cast<double>(*fs) * 1e-15;
          ++n_.qerr;
        }
      }
      return;
    }
    if (nmea::is_proprietary(*p, "STM", "UTC")) {
      const auto d = nmea::decode_pstm_utc(*p);
      if (!d) {
        ++n_.undecoded;
        return;
      }
      st_.time = d->time;
      st_.date = d->date;
      st_.gps_seconds = d->timestamp_s;
      if (d->gps_utc_leap_s)
        st_.leap_seconds = *d->gps_utc_leap_s;
    }
  }

  nmea::basic_framer<256> framer_;
  receiver_state st_{};
  receiver_counters n_{};
  std::optional<double> qerr_;
};

} // namespace vtr::gpsdo_hat
