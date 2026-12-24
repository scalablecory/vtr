// A pizza is ordered by radio. Any message may get lost, so the customer asks again until
// there is an answer. Nothing here knows that the radio is simulated.
#pragma once

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

// guide: tell
inline bool aloud = true;

inline void tell(exec::executor& ex, const char* what) {
  if (aloud)
    std::printf("%5.2f s  %s\n", static_cast<double>(ex.now().ns) / 1e9, what);
}

inline std::string_view text_of(const lease& paper) {
  return {reinterpret_cast<const char*>(paper.bytes().data()), paper.bytes().size()};
}
// guide: end

// guide: customer
// Orders once a second until the shop repeats the order. False after ten times.
template <io::datagram_socket Socket>
task<bool> order_pizza(exec::executor& ex, Socket& radio, auto& papers, io::ipv4_endpoint shop,
                       std::string_view order) {
  for (int attempt = 0; attempt < 10; ++attempt) {
    tell(ex, "customer: a pizza, please");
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
        tell(ex, "customer: thank you");
        co_return true;
      }
    }
    co_await ex.sleep_until(next_attempt); // whatever went wrong, not at once again
  }
  co_return false;
}
// guide: end

// guide: shop
struct kitchen {
  bool careful = false; // looks whether it has had an order before
  int pizzas = 0;
  std::set<std::string> orders{};

  void take(std::string_view order) {
    const bool is_new = orders.emplace(order).second;
    if (is_new || !careful)
      ++pizzas;
  }
};

// Bakes what is ordered and repeats the order, until it is told to close.
template <io::datagram_socket Socket>
task<void> run_shop(exec::executor& ex, Socket& radio, auto& papers, kitchen& oven,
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
    tell(ex, "shop:     it is on its way");
    (void)co_await radio.send_to(std::move(order.buffer), order.status->source);
  }
}
// guide: end
