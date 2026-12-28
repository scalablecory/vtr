// A pizza is ordered by radio. Any message may get lost, so the customer asks again until
// there is an answer. Nothing here knows that the radio is simulated.
#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

inline std::string_view text_of(const lease& paper) {
  return {reinterpret_cast<const char*>(paper.bytes().data()), paper.bytes().size()};
}

// Orders once a second until the shop repeats the order, ten times at most. `thanked` says
// whether it did.
template <io::datagram_socket Socket>
task<void> order_pizza(exec::executor& ex, Socket& radio, auto& papers, io::ipv4_endpoint shop,
                       std::string_view order, bool& thanked) {
  for (int attempt = 0; attempt < 10; ++attempt) {
    if (lease paper = papers.try_acquire()) { // no memory is as good as lost
      std::memcpy(paper.append(static_cast<std::uint32_t>(order.size())).data(), order.data(),
                  order.size());
      (void)co_await radio.send_to(std::move(paper), shop);
    }

    const auto next_attempt = ex.now() + time::seconds(1);
    if (lease paper = papers.try_acquire()) {
      io::cancel_source give_up;
      const exec::executor::deadline limit(ex, give_up, next_attempt);
      const auto answer = co_await radio.receive_from(std::move(paper), give_up.token());
      if (answer.status && answer.status->source == shop && text_of(answer.buffer) == order) {
        thanked = true;
        co_return;
      }
    }
    co_await ex.sleep_until(next_attempt); // whatever went wrong, not at once again
  }
}

// Bakes what is ordered and repeats the order, until it is told to close.
template <io::datagram_socket Socket>
task<void> run_shop(exec::executor& ex, Socket& radio, auto& papers, auto& oven,
                    io::cancel_token closing) {
  while (!closing.requested()) {
    lease paper = papers.try_acquire();
    if (!paper) { // no memory now, perhaps in a second
      co_await ex.sleep_for(time::seconds(1), closing);
      continue;
    }
    auto order = co_await radio.receive_from(std::move(paper), closing);
    if (!order.status) { // closing, or something went wrong: then not at once again
      co_await ex.sleep_for(time::seconds(1), closing);
      continue;
    }
    oven.take(text_of(order.buffer));
    (void)co_await radio.send_to(std::move(order.buffer), order.status->source);
  }
}
