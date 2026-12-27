// What a time server told, and how it is asked (vtr/ntp/ask.hpp).
#pragma once

#include <cstdint>
#include <vtr/io/address.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/fixed.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::ntp {

// How ntp::ask goes about it.
struct ask_options {
  // The whole call takes no longer: the name, every address of it, every question.
  time::duration within = time::seconds(10);
  // How many times the server that answered is asked. Two seconds lie between two questions, and
  // the shortest round trip counts. One is right for a program that a person waits for; more
  // give a smaller error where the way there is busy. `within` cuts them short: eight need 15 s.
  unsigned exchanges = 1;
  std::uint16_t port = ntp::port;

  static constexpr unsigned most_exchanges = 8; // as many as RFC 5905 has in one burst
  [[nodiscard]] constexpr bool valid() const noexcept {
    return within > time::duration::zero() && exchanges >= 1 && exchanges <= most_exchanges &&
           port != 0;
  }
};

// The time at one moment.
class reading {
public:
  constexpr reading(const timebase::utc_time& utc, time::duration error) noexcept
      : utc_(utc), error_(error) {}
  // For timebase::format.
  [[nodiscard]] constexpr const timebase::utc_time& utc() const noexcept { return utc_; }
  // The right time is no further away than this, if the server tells the truth.
  [[nodiscard]] constexpr time::duration error() const noexcept { return error_; }

private:
  timebase::utc_time utc_;
  time::duration error_;
};

// A second that the server says will be put in or left out at the end of a day soon.
enum class leap_second : std::uint8_t { none, inserted, removed };

// What the server told. `at` makes a clock of it, for a device that has none.
struct answer {
  time::duration error;      // the time is right to within this, if the server tells the truth
  time::duration round_trip; // on the way there and back
  std::uint8_t stratum;      // 1: the server has a reference clock; else one more than its server
  leap_second leap;
  io::ipv6_address server; // the address that answered; an IPv4 one is mapped
  timebase::instant told;  // the time at `when`
  time::instant when;      // on the loop's clock: when the answer came

  // The time when the loop's clock says `now`: `told.at(net.loop().now())`. The error grows by
  // `drift` of what has passed; and by a second once the day is over at whose end a leap second
  // may come.
  [[nodiscard]] reading at(time::instant now) const noexcept;

  // How much a computer's stopwatch may go wrong: 15 parts in a million (RFC 5905's PHI), which
  // is 1.3 s in a day.
  static constexpr std::int64_t drift_per_million = 15;
};

// The same on a network whose computer has a clock of its own, and how wrong that one is.
struct compared_answer : answer {
  timebase::offset offset; // this computer's clock; timebase::format says it in words

  // This computer's clock is as right as this answer can tell: `offset` is within `error`, and
  // means nothing then.
  [[nodiscard]] constexpr bool clock_is_right() const noexcept { return offset.size() <= error; }
};

} // namespace vtr::ntp
