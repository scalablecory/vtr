// What the three address objects share: the wait for an address.
#pragma once

#include <expected>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net_config/detail/run_waits.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// The base of an address object `Self`, whose now() gives a `State`.
template <class Self, class State>
class address_waits : public state_waits<Self, State> {
public:
  using address_type = typename State::address_type;

  // Until there is an address that may be used. `canceled` when `stop` is, or when run() has
  // ended. Throws: `out_of_space` when there is no memory for the wait.
  task<io::outcome<address_type>> wait_for_address(io::cancel_token stop = {}) {
    const typename run_waits::run_mark before = this->mark();
    while (true) {
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      const address_type address = this->self().now().address;
      if (!address.is_any())
        co_return address;
      if (this->ended_since(before))
        co_return std::unexpected(io::error::canceled);
      (void)co_await this->changed().wait(stop);
    }
  }
  // The same for at most `limit`, and then `timed_out`. Awaited at once.
  auto wait_for_address(time::duration limit, io::cancel_token stop = {}) {
    return io::within(this->loop(), limit, stop,
                      [this](io::cancel_token either) { return wait_for_address(either); });
  }

protected:
  using state_waits<Self, State>::state_waits;
  ~address_waits() = default;
};

} // namespace vtr::net::detail
