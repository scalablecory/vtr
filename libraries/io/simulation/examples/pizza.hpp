// A pizza is ordered by radio. Any message may get lost, so the customer asks again until
// there is an answer. Nothing here knows that the radio is simulated.
#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

inline bool aloud = true;

inline void tell(exec::executor& ex, const char* what) {
  if (aloud)
    std::printf("%5.2f s  %s\n", static_cast<double>(ex.now().ns) / 1e9, what);
}

// guide: say
template <io::datagram_socket Socket>
task<void> say(Socket& radio, lease paper, std::string_view text, io::ipv4_endpoint to) {
  if (!paper)
    co_return; // no memory: as good as lost
  paper.clear();
  std::memcpy(paper.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await radio.send_to(std::move(paper), to);
}
// guide: end

// guide: customer
// Asks for one pizza, once a second. False when nobody has answered after ten times.
template <io::datagram_socket Socket>
task<bool> order_pizza(exec::executor& ex, Socket& radio, auto& papers, io::ipv4_endpoint shop) {
  for (int attempt = 0; attempt < 10; ++attempt) {
    tell(ex, "customer: a pizza, please, for order 17");
    co_await say(radio, papers.try_acquire(), "pizza, 17", shop);

    const auto next_attempt = ex.now() + time::seconds(1);
    if (lease paper = papers.try_acquire()) {
      io::cancel_source give_up;
      const exec::executor::deadline limit(ex, give_up, next_attempt);
      const auto answer = co_await radio.receive_from(std::move(paper), give_up.token());
      if (answer.status && answer.status->source == shop) {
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
  bool careful = false; // looks whether it has had this order before
  int pizzas = 0;
  std::string last_order{};

  void take(std::string_view order) {
    if (careful && order == last_order)
      return;
    last_order = order;
    ++pizzas;
  }
};

// Bakes what is ordered and answers, until it is told to close.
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
    const auto text = order.buffer.bytes();
    oven.take({reinterpret_cast<const char*>(text.data()), text.size()});
    tell(ex, "shop:     it is on its way");
    co_await say(radio, std::move(order.buffer), "on its way", order.status->source);
  }
}
// guide: end
