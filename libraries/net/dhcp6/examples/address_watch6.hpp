// For your program to take: waiting for the machine's address, and words for why there is none.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/executor.hpp>

// guide: wait
// Whether the machine has an address that it may use. While the client is still checking that
// no neighbor uses it, it may not.
template <class Client>
bool has_address(const Client& client) {
  return client.bound() && client.current() != vtr::dhcp6::state::checking;
}

// Waits until has_address() is `wanted`; false when `limit` came first.
template <class Client>
vtr::task<bool> wait_for_address(const Client& client, vtr::exec::executor& loop,
                                 vtr::time::duration limit, bool wanted = true) {
  const vtr::time::instant end = loop.now() + limit;
  while (has_address(client) != wanted) {
    if (loop.now() >= end)
      co_return false;
    co_await loop.sleep_for(vtr::time::milliseconds(250)); // the client has no event for it
  }
  co_return true;
}
// guide: end

// guide: why
// Why there is no address, from what the client does now and what it has counted since `before`.
template <class Client>
const char* why_no_address(const vtr::dhcp6::client_stats& before, const Client& client) {
  using vtr::dhcp6::state;
  const vtr::dhcp6::client_stats& now = client.stats();
  if (client.current() == state::idle)
    return "no router has told us to ask for one";
  if (client.current() == state::information)
    return "the router has told us to ask for the name servers alone";
  if (now.receive_no_buffer != before.receive_no_buffer)
    return "this machine has no buffer free";
  if (now.declines != before.declines)
    return "another machine uses the address that we were given";
  if (client.current() == state::checking)
    return "we have one, and are checking that nobody else uses it";
  if (now.advertises != before.advertises)
    return "a server offers an address, but does not give it";
  if (now.ignored != before.ignored)
    return "a server answers, but has no address for us";
  return "no server answers";
}
// guide: end
