// What ntp::ask does without knowing its network.
#include <vtr/ntp/detail/ask_over.hpp>

namespace vtr::ntp::detail {

ask_error why_no_address(dns::status ended) noexcept {
  switch (ended) {
  case dns::status::local_name:
    return ask_error::local_name;
  case dns::status::timed_out:
    return ask_error::names_silent;
  case dns::status::server_failure:
  case dns::status::no_servers:
    return ask_error::names_failed;
  case dns::status::no_resources:
    return ask_error::no_memory;
  default: // no such name, or one without an address
    return ask_error::no_such_name;
  }
}

ask_error own(net::connect_error told, ask_error found) noexcept {
  switch (told) {
  case net::connect_error::no_cable:
    return ask_error::no_cable;
  case net::connect_error::no_address:
    return ask_error::no_address;
  case net::connect_error::no_name_server:
    return ask_error::no_name_server;
  case net::connect_error::not_running:
    return ask_error::not_running;
  default:
    return found;
  }
}

void raise_ask_error(ask_error why) {
  switch (why) {
  case ask_error::bad_options:
    raise<invalid_argument>(why);
  case ask_error::no_random_numbers:
    raise<io_failure>(why);
  case ask_error::no_memory:
    raise<out_of_space>(why);
  case ask_error::broken_answer:
    raise<protocol_failure>(why);
  default:
    raise<connection_failure>(why);
  }
}

compared_answer compare(const answer& told, const clock_reading& seen) noexcept {
  // It was read at some time between the two, and says one that is up to `step` before its own.
  const time::duration spread = seen.after - seen.before;
  const reading right = told.at(seen.before + spread / 2);
  const auto as_instant = [](std::int64_t posix, std::uint64_t fraction) {
    return instant::from_q64((timebase::q64(posix) << 64) +
                             timebase::q64(wide::UInt<128>(fraction)));
  };
  constexpr std::uint64_t a_second = 1'000'000'000;
  // Both on the scale that a computer's clock counts, 86400 seconds a day.
  const instant own =
      as_instant(static_cast<std::int64_t>(seen.unix_ns / a_second), 0) +
      duration::nanoseconds(static_cast<std::int64_t>(seen.unix_ns % a_second) + seen.step.ns / 2);
  const duration ahead = own - as_instant(right.utc().posix, right.utc().fraction);
  compared_answer out{told, timebase::ahead(timebase::s(ahead.seconds_double()))};
  out.error += (right.error() - told.error) + (spread + seen.step) / 2 + time::nanoseconds(1);
  return out;
}

} // namespace vtr::ntp::detail
