// Plays an input as what happens to detail::asking during one call, for asking_fuzz and for
// ntp_keeper_play_test, which shows that the checks here see what they look for.
//
// The first byte has the options. Then come events, each a byte and what it needs:
//   0 mod 4: 48 bytes, a datagram of the server that was asked last, as they are
//   1 mod 4: 48 bytes, the same with the number of the last question, so that it is looked at
//   2 mod 4: time goes by until the plan wants something
//   3 mod 4: the last question could not leave, which is heard once of each
// The byte's upper six bits are milliseconds that go by first.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/ntp/detail/asking.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ntp::fuzzing {

// What is wrong with a plan's behaviour; null when nothing is.
struct played {
  const char* wrong = nullptr;
  unsigned questions = 0;
  bool answered = false;
};

inline played play(std::span<const std::byte> input) {
  played out;
  if (input.empty())
    return out;
  const auto next_byte = [&] {
    const auto b = std::to_integer<unsigned>(input.front());
    input = input.subspan(1);
    return b;
  };
  const ask_options how{.exchanges = 1 + next_byte() % ask_options::most_exchanges};
  detail::asking plan(how, {1, 2}, {});
  const std::array servers = {
      io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1),
      io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 1))};
  for (const auto& each : servers)
    plan.found(each);
  plan.looked_up();
  plan.looked_up();

  time::instant now{};
  std::array<time::instant, 2> asked_at{time::instant{} - time::seconds(9),
                                        time::instant{} - time::seconds(9)};
  io::ipv6_endpoint last{};
  timestamp number{};
  bool over = false;
  bool leaving = false; // the last question may still turn out not to have left
  // Does what the plan says; time goes by when `waits`.
  const auto turn = [&](bool waits) {
    for (int i = 0; !over && i < 4; ++i) {
      const auto does = plan.next(now);
      over = does.what == detail::asking::order::over;
      if (does.what == detail::asking::order::send) {
        ++out.questions;
        leaving = true;
        last = does.to;
        number = decode(does.question)->transmit;
        time::instant& before = asked_at[last.address() == servers[0] ? 0 : 1];
        if (now - before < detail::asking::spacing)
          out.wrong = "one server is asked twice within two seconds";
        before = now;
      }
      if (does.what != detail::asking::order::wait)
        continue;
      if (does.until <= now)
        out.wrong = "it waits for a time that is over";
      if (!waits)
        return;
      now = does.until;
      waits = false;
    }
  };
  turn(false);
  while (!input.empty() && !over) {
    const unsigned event = next_byte();
    now = now + time::milliseconds(event >> 2);
    if ((event & 3) < 2) {
      if (input.size() < packet_size)
        break;
      std::array<std::byte, packet_size> bytes;
      std::memcpy(bytes.data(), input.data(), packet_size);
      input = input.subspan(packet_size);
      if ((event & 3) == 1) {
        packet question;
        question.transmit = number;
        std::array<std::byte, packet_size> sent;
        (void)encode(question, sent);
        std::memcpy(&bytes[24], &sent[40], 8); // the origin is the question's transmit time
      }
      plan.heard(bytes, last, now);
    } else if ((event & 3) == 3 && leaving) {
      leaving = false;
      const bool refused = (event & 4) != 0;
      plan.not_sent(now, refused ? ask_error::held_back : ask_error::no_way, refused);
      asked_at[last.address() == servers[0] ? 0 : 1] = now - time::seconds(1);
    }
    turn((event & 3) == 2);
  }
  while (!over)
    turn(true);

  if (now > time::instant{} + how.within + time::milliseconds(63))
    out.wrong = "the call takes longer than it may";
  if (const auto& told = plan.result()) {
    out.answered = true;
    if (told->error <= time::duration::zero() || told->round_trip <= time::duration::zero())
      out.wrong = "an error or a round trip that is not over zero";
    if (told->error > how.within + time::seconds(2))
      out.wrong = "an error that nothing explains";
    if (told->stratum == 0 || told->stratum > 15)
      out.wrong = "a server is believed that has no time";
    const std::int64_t year =
        timebase::civil_from_days(told->at(told->when).utc().posix / 86400).year;
    if (year < 1972 || year > 2108)
      out.wrong = "a year that NTP cannot mean";
  }
  return out;
}

} // namespace vtr::ntp::fuzzing
