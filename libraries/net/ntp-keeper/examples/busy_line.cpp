// What a second question is good for: a clock that is right, asked over a line that somebody else
// fills just then, once with one question and once with four.
#include <print>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/ntp/testing/time_server.hpp>
#include <vtr/time/text.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;
using namespace vtr::literals;

task<void> compare(auto& net, ntp::testing::time_server& server) {
  for (const unsigned questions : {1, 4}) {
    server.how.detour = 200_ms; // the first answer is held up on its way back
    // guide: exchanges
    const auto told = co_await ntp::ask(net, "time.example", {.exchanges = questions});
    // guide: end
    std::println("{} asked: {}, give or take {}", questions, timebase::format(told.offset).c_str(),
                 time::text(told.error).c_str());
  }
}

int main() {
  net::testing::made_up_network net;
  ntp::testing::time_server server(net, "time.example");
  net::run(net, [&](auto& on) { return compare(on, server); });
}
