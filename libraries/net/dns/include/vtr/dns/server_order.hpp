// In what order a resolver asks its servers: an option of its type (dns::resolver's `Order`).
//
// silent_last (decision 0248 item 11): a server that is silent is asked after the others for
// five minutes, so that a dead first server costs two lookups their two seconds, and not each
// one. The order is the program's otherwise, because a company's first server knows names that
// the second does not. What "there is no such name" from a server is worth while one before it is
// silent is detail/next_question.hpp's rule.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/time/time.hpp>

namespace vtr::dns {

inline constexpr std::size_t most_servers = 3; // a resolver's

// The servers are asked as they were given. The default: it has no state.
struct as_given {};

// The silent ones are asked last. One resolver's record of its servers, each by its place in
// the order that the program gave.
class silent_last {
public:
  // So many questions in a row without a reply make a server silent, whether one lookup asked
  // them or two. A single lost packet does not.
  static constexpr unsigned silent_after = 2;
  // So long a silent server is asked last. Then one lookup asks it in its place again.
  static constexpr time::duration asked_last_for = time::seconds(5 * 60);

  // The order for one round over the servers.
  using order = std::array<std::uint8_t, most_servers>;

  // The first `count` servers in the order in which to ask them now: the silent ones last, and
  // each part as the program gave it. A silent one whose time is over is in its place for this
  // round alone, unless it replies: the next lookup need not wait for the same trial.
  [[nodiscard]] order round(std::size_t count, time::instant now) noexcept {
    order out{};
    std::array<bool, most_servers> last{};
    std::size_t placed = 0;
    for (std::size_t i = 0; i < count; ++i) {
      record& each = servers_[i];
      last[i] = is_silent(i, now);
      if (last[i])
        continue;
      if (each.unanswered >= silent_after)
        each.trial_at = now + asked_last_for;
      out[placed++] = static_cast<std::uint8_t>(i);
    }
    for (std::size_t i = 0; i < count; ++i)
      if (last[i])
        out[placed++] = static_cast<std::uint8_t>(i);
    return out;
  }

  // The server has replied to a question, whatever it said.
  void heard(std::size_t server) noexcept { servers_[server] = {}; }
  // It got its time and did not.
  void missed(std::size_t server, time::instant now) noexcept {
    if (servers_[server].unanswered < silent_after)
      ++servers_[server].unanswered;
    servers_[server].trial_at = now + asked_last_for;
  }
  // Nothing is known of any: the network is back.
  void forget() noexcept { servers_ = {}; }
  // The servers are others now: `from[i]` is the place that the one at i had before, or
  // most_servers for a new one. What is known of one that stays goes with it.
  void moved(const order& from) noexcept {
    const auto had = servers_;
    for (std::size_t i = 0; i < from.size(); ++i)
      servers_[i] = from[i] < most_servers ? had[from[i]] : record{};
  }

  // Whether the server is known as silent, and asked last for it.
  [[nodiscard]] bool is_silent(std::size_t server, time::instant now) const noexcept {
    return servers_[server].unanswered >= silent_after && now < servers_[server].trial_at;
  }

private:
  struct record {
    std::uint8_t unanswered = 0; // questions in a row without a reply, `silent_after` at most
    time::instant trial_at{};    // of a silent one: when it is asked in its place again
  };
  std::array<record, most_servers> servers_{};
};

// silent_last for a machine that hears of its servers while a lookup runs: `look(who)` is called
// before each question. Two pointers that only who needs them pays for.
class silent_last_renewed : public silent_last {
public:
  void look_before_each(void (*look)(void* who) noexcept, void* who) noexcept {
    look_ = look;
    who_ = who;
  }
  void look_again() const noexcept {
    if (look_ != nullptr)
      look_(who_);
  }

private:
  void (*look_)(void* who) noexcept = nullptr;
  void* who_ = nullptr;
};

} // namespace vtr::dns
