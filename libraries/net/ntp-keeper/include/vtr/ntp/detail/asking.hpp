// Whom to ask for the time, when, and what to believe: ntp::ask without its network. The time is
// an argument, so all of it can be tested by itself.
//
// `next` says what to do now. What happens meanwhile is told to the others: `found` for each
// address, `looked_up` once for each of the two lookups, `not_sent` when a question could not
// leave, `heard` for each datagram.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/io/address.hpp>
#include <vtr/ntp/answer.hpp>
#include <vtr/ntp/ask_error.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ntp::detail {

class asking {
public:
  // The time between two questions to one server, at least: RFC 5905's in a burst. While a
  // server is silent it doubles.
  static constexpr time::duration spacing = time::seconds(2);
  // And until the next address of the name is asked beside the first.
  static constexpr time::duration head_start = time::seconds(1);
  // Until a question that could not leave is tried again.
  static constexpr time::duration send_pause = time::seconds(1);
  // Two answers of one server that differ by this much more than their round trips explain: its
  // clock was set in between, not adjusted (RFC 5905's step threshold).
  static constexpr time::duration step = time::milliseconds(128);

  // `how` is valid(). `secret` makes the numbers that an answer has to repeat.
  asking(const ask_options& how, const random::key& secret, time::instant now) noexcept
      : how_(how), began_(now), end_(now + how.within), first_after_(now), numbers_(secret),
        more_(how.exchanges - 1) {}

  // An address of the name, from either lookup. What nobody can have is left out.
  void found(const io::ipv6_address& at) noexcept;
  // One lookup is over; `why` when it found nothing.
  void looked_up(std::optional<ask_error> why = std::nullopt) noexcept;

  // What to do now.
  struct order {
    enum kind : std::uint8_t {
      wait, // until `until`, or until something has happened
      send, // `question` to `to`, which may take until `until`
      over, // see result()
    } what;
    time::instant until;
    io::ipv6_endpoint to;
    std::array<std::byte, packet_size> question;
  };
  [[nodiscard]] order next(time::instant now) noexcept;
  // What the last `send` said did not leave, and why, as a reason for the whole call. An address
  // is given up at once for only_ipv6, and when it failed twice for a reason that lasts: what a
  // system has refused twice it does not allow in the next seconds.
  void not_sent(time::instant now, ask_error why = ask_error::no_way, bool lasts = false) noexcept;
  void heard(std::span<const std::byte> datagram, const io::ipv6_endpoint& from,
             time::instant now) noexcept;

  // After `over`: the answer, or why there is none.
  [[nodiscard]] const std::optional<answer>& result() const noexcept { return result_; }
  [[nodiscard]] ask_error why() const noexcept { return why_; }

private:
  // A question on its way. An answer to it takes its number away, so a second one fits none.
  struct question {
    timestamp number{}; // zero: none
    time::instant sent{};
  };
  // An address of the name.
  struct place {
    enum state : std::uint8_t { fresh, asked, out } is = fresh;
    std::uint8_t times = 0;                // that it was asked
    bool stuck = false;                    // the last question failed for a reason that lasts
    ask_error trouble = ask_error::no_way; // why the last one that did not leave stayed
    io::ipv6_address at{};
    time::instant last{}, due{};       // when it was asked, and is again if it stays silent
    std::array<question, 4> waiting{}; // the latest is at (times - 1) % 4
  };
  // The best answer yet, and how far off it may be by the round trip alone.
  struct best_answer {
    answer said;
    duration by_way, by_server;
  };

  [[nodiscard]] place* fresh_one() noexcept;
  [[nodiscard]] order ask(place& whom, time::instant now) noexcept;
  void refused(place& by, ask_error why, time::instant now) noexcept;
  // `wait`: from the question to its answer, the server's own time included.
  void believe(place& whom, const packet& said, duration offset, duration round_trip, duration wait,
               time::instant now) noexcept;
  void finish() noexcept;
  void give_up() noexcept;
  [[nodiscard]] ask_error why_no_way() const noexcept; // where nothing left this machine
  // The stopwatch's time as an instant about the middle of the years that NTP can mean here.
  [[nodiscard]] instant stopwatch(time::instant now) const noexcept;

  ask_options how_;
  time::instant began_, end_, first_after_; // the last: when the next fresh address is asked
  random::generator numbers_;
  std::array<place, 8> places_{}; // two answers of a name server
  std::uint8_t known_ = 0;        // of places_
  std::uint8_t lookups_ = 2;      // still to come
  bool senseless_ = false;        // an answer to a question made no sense
  bool over_ = false;
  unsigned more_;           // questions for the chosen server, after its first answer
  place* chosen_ = nullptr; // the one that answered
  place* last_ = nullptr;   // the one asked last
  ask_error name_trouble_ = ask_error::no_such_name;
  std::optional<ask_error> refusal_; // the latest server's
  std::optional<best_answer> best_;
  duration wandered_{}; // how much more its answers differ than their round trips explain
  std::optional<answer> result_;
  ask_error why_ = ask_error::nobody_answers;
};

} // namespace vtr::ntp::detail
