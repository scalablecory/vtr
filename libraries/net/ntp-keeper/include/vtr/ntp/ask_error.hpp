// Why ntp::ask has no answer (vtr/ntp/ask.hpp): one list for all the steps, from the name to what
// the server says about its own clock.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::ntp {

// Each has its text below, which reads well behind the name of the server.
enum class ask_error : std::uint8_t {
  // The name.
  no_such_name,
  local_name, // one under .local, which nobody here answers
  names_silent,
  names_failed,
  // The way there.
  nobody_answers,
  no_way,    // not one question left this machine
  only_ipv6, // that is why: the name has no IPv4 address, and this machine no IPv6
  held_back, // that is why: the system refuses to send it, as a firewall makes Linux do
  // The same way, where the network knows that it is this machine's own trouble.
  no_cable,
  no_address,
  no_name_server,
  not_running, // its net::run is over
  // What the server says.
  asked_too_often,
  refuses,
  not_synchronized,
  too_uncertain,
  clock_jumped,
  broken_answer,
  // What the program asked for, and this machine.
  bad_options,
  no_random_numbers,
  no_memory,
};

constexpr error_list<ask_error, 21> errors_of(ask_error) noexcept {
  using enum ask_error;
  return {
      "ntp",
      {{no_such_name, "there is no such name"},
       {local_name, "names under .local are found on the local network, by mDNS, which was "
                    "not asked"},
       {names_silent, "no name server answered"},
       {names_failed, "the name servers could not say, or none is set"},
       {nobody_answers, "nobody there says the time"},
       {no_way, "this machine has no way there"},
       {only_ipv6, "it is reached over IPv6 alone, which this machine does not have"},
       {held_back, "this machine does not let the question out; its own firewall may forbid it"},
       {no_cable, "this machine has no link: no cable is plugged in, or its other end is off"},
       {no_address, "this machine has no address: nobody on its network gave it one"},
       {no_name_server, "this machine was not told of any name server"},
       {not_running, "this machine's network does not run: the program that net::run was "
                     "given has ended, or not begun"},
       {asked_too_often, "it wants to be asked less often"},
       {refuses, "it does not tell this machine the time"},
       {not_synchronized, "its own clock is not set"},
       {too_uncertain, "it says itself that its clock may be wrong by more than a second"},
       {clock_jumped, "its clock was set while it was asked"},
       {broken_answer, "what it answered makes no sense as the time"},
       {bad_options, "one of the options cannot be: `within` is over zero, `exchanges` from 1 "
                     "to 8, and `port` not 0"},
       {no_random_numbers, "this machine gives no random numbers"},
       {no_memory, "there is no memory or socket left to ask for the time"}}};
}
constexpr errc to_errc(ask_error code) noexcept {
  using enum ask_error;
  switch (code) {
  case no_such_name:
  case local_name:
    return errc::not_found;
  case names_silent:
  case nobody_answers:
    return errc::timed_out;
  case names_failed:
  case no_way:
  case held_back:
    return errc::host_unreachable;
  case only_ipv6:
  case no_cable:
  case no_address:
  case no_name_server:
  case not_running:
    return errc::network_unreachable;
  case asked_too_often:
  case refuses:
    return errc::connection_refused;
  case not_synchronized:
  case too_uncertain:
  case clock_jumped:
  case no_random_numbers:
    return errc::io_failure;
  case broken_answer:
    return errc::protocol_violation;
  case bad_options:
    return errc::invalid_argument;
  case no_memory:
    break;
  }
  return errc::no_space;
}

} // namespace vtr::ntp
