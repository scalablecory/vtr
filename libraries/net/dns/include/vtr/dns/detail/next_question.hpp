// What a lookup does next, from what it knows of each server of the list as it is now: whom it
// asks, or how it ends. A company's first server knows names that the second does not, so "there
// is no such name" is only worth what the servers before the one that said it have said.
//
// The rule. Such an answer is final, and may be remembered as long as it says, when the first
// server of the list has said it. From another one it stands in for those before it. One of them
// that was not asked yet, or was silent and has tries left, is asked, unless it is known as silent
// at that moment: then it is not asked, and the no is given. Without this a dead first server would
// make each misspelt name slow. The no is given too when those before have failed, or were silent
// to the end. A no that is given so is held as a failure is (RFC 9520 3.2): for seconds, which
// double while the name is asked for, and until one before it is heard.
//
// Without such an answer a lookup fails when no server is left that may still say something: each
// was asked, and has failed or was silent as often as it may be asked. One that failed is asked
// again only when another was silent since: at once it would say the same (RFC 9520 3.2).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::dns::detail {

// What came of a lookup's last question to one server.
enum class came : std::uint8_t {
  nothing_yet,
  said_no,        // no such name, or no address of this kind
  failure,        // it replied, and could not say
  failure_before, // the same, and another was silent since
  silence,
  unsent, // no query could leave
};

// One server as one lookup knows it.
struct asked_server {
  came last = came::nothing_yet;
  std::uint8_t times = 0; // that it was asked
  bool as_silent = false; // known as silent now: written before each next_step

  // Whether it may still say something when it is asked again.
  [[nodiscard]] constexpr bool may_say(unsigned attempts) const noexcept {
    return last != came::said_no && last != came::failure && times < attempts;
  }
};

// The lookup's next step.
struct next_step {
  enum class kind : std::uint8_t {
    ask_one,      // the server at `at`, which stands before one that said no
    ask_in_order, // one that was asked `times` times, in the resolver's order
    final_no,     // the answer of the server at `at`, which may be remembered as long as it says
    given_no,     // the same, which is held as a failure is
    failed,       // nobody is left to ask
  };
  kind what = kind::failed;
  std::size_t at = 0;
  unsigned times = 0;
};

[[nodiscard]] constexpr next_step step_after(std::span<const asked_server> servers,
                                             unsigned attempts) noexcept {
  using enum next_step::kind;
  std::size_t no = 0;
  while (no < servers.size() && servers[no].last != came::said_no)
    ++no;
  const bool any_no = no < servers.size();
  // The one that was asked least, of those before the no, or of all.
  std::size_t least = servers.size();
  for (std::size_t i = 0; i < no; ++i) {
    const asked_server& each = servers[i];
    const bool for_a_no =
        (each.last == came::nothing_yet || each.last == came::silence) && !each.as_silent;
    if (each.may_say(attempts) && (!any_no || for_a_no) &&
        (least == servers.size() || each.times < servers[least].times))
      least = i;
  }
  if (least != servers.size())
    return {any_no ? ask_one : ask_in_order, least, servers[least].times};
  if (!any_no)
    return {};
  return {no == 0 ? final_no : given_no, no, 0};
}

} // namespace vtr::dns::detail
