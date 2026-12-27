// What time it is, by a time server's name (decision 0261, F):
//
//   const auto told = co_await ntp::ask(net, "time.lab.example");
//   if (!told.clock_is_right())
//     std::println("this computer's clock is {}", timebase::format(told.offset).c_str());
//
// It looks the name up, asks its addresses in turn until one answers, and asks again when a
// datagram was lost. On a network whose computer has a clock (`net.wall_clock()`) the answer says
// how wrong that is. A device without one keeps the time from the answer:
//
//   const ntp::answer told = co_await ntp::ask(net, "time.lab.example");
//   const ntp::reading now = told.at(net.loop().now()); // costs no packet, at any later time
//
// One server is believed: `error` bounds what the way there and the server's own word leave open,
// and says nothing of a server that lies. No answer is authenticated (NTS is not supported), so
// whoever is on the way can make one up. Nothing here sets a computer's clock.
//
// There is no server by default, as every one belongs to somebody: ask the user, or the network.
// It is for one question at a time, minutes apart at least; servers refuse who asks more often.
#pragma once

#include <optional>
#include <string_view>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/ntp/answer.hpp>
#include <vtr/ntp/ask_error.hpp>
#include <vtr/ntp/detail/ask_over.hpp>

namespace vtr::ntp {

// What `ask` gives on a Network: compared_answer where the computer has a clock, else answer.
template <net::network Network>
using answer_on = std::conditional_t<detail::has_wall_clock<Network>, compared_answer, answer>;

// Asks `server`, a name or an address as text. It is read until the task has ended. With a token
// the task gives a std::optional, empty when it was stopped. The forms with `names` look the
// name up there and not with the network's own resolver.
// Throws: ask_error: connection_failure for the name, the way there and what the server says of
// itself, protocol_failure (broken_answer), invalid_argument (bad_options), io_failure
// (no_random_numbers), out_of_space (no_memory); what the network's resolver throws, and its
// `bind` and sockets but for connection_failure, invalid_argument and io_failure, which cost an
// address its turn.
template <net::network Network>
task<answer_on<Network>> ask(Network& net, std::string_view server, ask_options how = {}) {
  return detail::never_stopped(detail::ask_or_stop<answer_on<Network>>(
      net, detail::own_names<Network>{&net}, server, how, {}));
}
template <net::network Network>
task<std::optional<answer_on<Network>>> ask(Network& net, std::string_view server, ask_options how,
                                            io::cancel_token stop) {
  return detail::ask_or_stop<answer_on<Network>>(net, detail::own_names<Network>{&net}, server, how,
                                                 stop);
}
template <net::network Network, class Names>
  requires detail::looks_up<Names>
task<answer_on<Network>> ask(Network& net, Names& names, std::string_view server,
                             ask_options how = {}) {
  return detail::never_stopped(detail::ask_or_stop<answer_on<Network>>(
      net, detail::their_names<Names>{&names}, server, how, {}));
}
template <net::network Network, class Names>
  requires detail::looks_up<Names>
task<std::optional<answer_on<Network>>> ask(Network& net, Names& names, std::string_view server,
                                            ask_options how, io::cancel_token stop) {
  return detail::ask_or_stop<answer_on<Network>>(net, detail::their_names<Names>{&names}, server,
                                                 how, stop);
}

} // namespace vtr::ntp
