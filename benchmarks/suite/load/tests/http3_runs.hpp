// Whole runs by HTTP/3 on virtual time against the server of stub_http3.hpp, for the tests of what
// is measured and of what goes wrong.
#pragma once

#include "../http3.hpp"
#include "../options.hpp"
#include "../quic_way.hpp"
#include "../report.hpp"
#include "../secure.hpp"
#include "../worker.hpp"
#include "stub_http3.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

namespace load::testing {

using network = vtr::net::testing::made_up_network;

inline bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

inline const right_answer hello{.status = 200, .content = "hello"};
inline constexpr std::uint16_t http3_port = 8443;
inline constexpr std::array<std::string_view, 1> speaks_h3{"h3"};
inline const std::string h3_settings = h3_frame(vtr::http3::frame_type::settings, "");

// One connection with one request at a time, for 2 s after 200 ms.
inline part http3_part() {
  part what;
  what.to = vtr::io::ipv6_endpoint(vtr::io::ipv6_address::loopback(), http3_port);
  what.page.secure = true;
  what.page.host = "localhost";
  what.page.authority = "localhost:8443";
  what.right = &hello;
  what.settles = vtr::time::milliseconds(200);
  what.measured = vtr::time::seconds(2);
  return what;
}

inline vtr::task<vtr::time::instant> now_of(network& net) { co_return net.loop().now(); }

// How a run's requests come, and for how many at once a connection has memory.
struct pace {
  double rate = 0;      // a second; 0: the closed loop
  std::size_t held = 0; // 0: for as many as the part has
};

template <class Net>
vtr::task<tally> work_of(Net& net, part mine, const belief& whom, pace load) {
  arrivals due(load.rate > 0 ? load.rate : 1, 1, 1);
  if (load.rate > 0)
    mine.due = &due;
  quic_network<Net> safe(net, mine.page.host, whom, load.held != 0 ? load.held : mine.at_once,
                         http3::common::most_of_one(mine.page, mine.right->of != nullptr));
  worker<quic_network<Net>, http3> work(safe, mine);
  auto line = [&] { return now_of(net); };
  tally told = co_await work.run(line);
  (void)co_await net.loop().sleep_for(vtr::time::milliseconds(1)); // the goodbyes are on their way
  co_return told;
}

inline vtr::task<void> end_after(network& net, vtr::time::duration time,
                                 vtr::exec::open_scope& scope) {
  (void)co_await net.loop().sleep_for(time, scope.token());
  scope.cancel();
}
// The server, or both of them one after the other, until `stop`.
inline vtr::task<void> serve_http3(network& net, const http3_behaviour& how, http3_served& seen,
                                   vtr::io::cancel_token stop) {
  if (how.forgets_after != vtr::time::duration{}) {
    http3_server<> first(net, http3_port, how, seen); // it outlives all that the scope runs
    co_await vtr::exec::with_scope(stop, [&](vtr::exec::open_scope& scope) {
      scope.start(first.serve(scope));
      return end_after(net, how.forgets_after, scope);
    });
  }
  http3_server<> server(net, http3_port, how, seen);
  co_await vtr::exec::with_scope(stop,
                                 [&](vtr::exec::open_scope& scope) { return server.serve(scope); });
}

template <class Net>
vtr::task<tally> work_and_stop(Net& net, const part& mine, const belief& whom,
                               const http3_behaviour& how, http3_served& seen, pace load,
                               vtr::exec::open_scope& scope) {
  scope.start(serve_http3(net, how, seen, scope.token()));
  tally told = co_await work_of(net, mine, whom, load);
  scope.cancel();
  co_return told;
}
template <class Net>
vtr::task<tally> measure(Net& net, const part& mine, const belief& whom, const http3_behaviour& how,
                         http3_served& seen, pace load) {
  co_return co_await vtr::exec::with_scope([&](vtr::exec::open_scope& scope) {
    return work_and_stop(net, mine, whom, how, seen, load, scope);
  });
}
template <class Net = network>
tally run_http3(const part& mine, http3_behaviour how, http3_served& seen, pace load = {}) {
  Net net;
  const vtr::tls::testing::test_credentials papers;
  const auto who = papers.who(speaks_h3);
  how.who = &who;
  belief whom;
  whom.exactly = vtr::tls::exact_certificate(who.chain.front());
  return vtr::net::run(net, [&](Net& on) { return measure(on, mine, whom, how, seen, load); });
}

inline double ms(histogram::reading read) { return static_cast<double>(read.time.ns) / 1e6; }
inline bool near(double value, double wanted, double within) {
  return std::abs(value - wanted) <= within;
}
inline std::uint64_t ends_of(const tally& seen) {
  return seen.right + seen.wrong_status + seen.wrong_content + seen.changed + seen.malformed +
         seen.lost + seen.cut_off + seen.idle_lost + seen.unanswered;
}
inline std::string words_of(const tally& told) {
  const std::vector<const char*> typed{"https://localhost/", "--http3"};
  const auto options = read_options(typed);
  const std::vector<tally> runs{told};
  return options ? report(*options, 1, true, runs, {}) : "";
}

} // namespace load::testing
