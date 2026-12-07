// Timer service: what protocol clients (DHCP, mDNS) need from a scheduler, so they stay
// independent of the executor. exec::executor satisfies it.
//   now(): current time on the service's clock
//   sleep_until(at, token): awaiter completing with success at `at`, or error::canceled
//   deadline(service, source, at): RAII object that cancels `source` at `at`
#pragma once

#include <concepts>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io {

template <class T>
concept timer_service = requires(T& t, time::instant at, cancel_token tok, cancel_source& src) {
  { t.now() } -> std::same_as<time::instant>;
  { t.sleep_until(at, tok) } -> awaiter_of<result<void>>;
  typename T::deadline;
  requires std::constructible_from<typename T::deadline, T&, cancel_source&, time::instant>;
};

} // namespace vtr::io
