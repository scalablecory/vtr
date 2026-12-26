// system_network::ctrl_c, with signals that this process sends to itself.
#include <csignal>
#include <tuple>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::system_network;

namespace {

using handler = void (*)(int);
handler handler_of(int signal) {
  struct ::sigaction now{};
  (void)::sigaction(signal, nullptr, &now);
  return now.sa_handler;
}

struct heard {
  bool first = false, second = false;
  handler meanwhile = SIG_ERR, after_one = SIG_ERR; // SIGINT's
};

template <class Then>
task<void> act(io::cancel_source& stop, Then& then, heard& out) {
  out.meanwhile = handler_of(SIGINT);
  then(stop);
  out.after_one = handler_of(SIGINT);
  co_return;
}
// Two calls wait; then `then` happens.
template <class Then>
task<heard> wait_twice(system_network& net, Then then) {
  heard out;
  io::cancel_source stop;
  std::tie(out.first, out.second, std::ignore) =
      co_await when_all(net.ctrl_c(stop.token()), net.ctrl_c(stop.token()), act(stop, then, out));
  co_return out;
}
template <class Then>
heard waited(Then then) {
  return net::run([&](auto& net) { return wait_twice(net, then); });
}

} // namespace

TEST_CASE("net linux: everybody who waits hears of Ctrl-C, and the next one ends the program") {
  for (const int signal : {SIGINT, SIGTERM, SIGINT}) {
    const heard one = waited([&](io::cancel_source&) { (void)::raise(signal); });
    CHECK(one.first);
    CHECK(one.second);
    CHECK(one.meanwhile != SIG_DFL);
    CHECK(one.after_one == SIG_DFL); // which ends it
    CHECK(handler_of(SIGTERM) == SIG_DFL);
  }
}

TEST_CASE("net linux: who no longer waits for Ctrl-C leaves it as it was") {
  const heard one = waited([](io::cancel_source& stop) { stop.request_cancel(); });
  CHECK(!one.first);
  CHECK(!one.second);
  CHECK(one.meanwhile != SIG_DFL);
  CHECK(handler_of(SIGINT) == SIG_DFL);
  CHECK(handler_of(SIGTERM) == SIG_DFL);
}

TEST_CASE("net linux: a Ctrl-C that came as nobody waited any more is not kept for the next") {
  const heard both = waited([](io::cancel_source& stop) {
    stop.request_cancel();
    (void)::raise(SIGINT);
  });
  (void)both;
  const heard next = waited([](io::cancel_source& stop) { stop.request_cancel(); });
  CHECK(!next.first);
  CHECK(!next.second);
}

TEST_CASE("net linux: signals that are ignored, or the program's own, stay so") {
  static bool own = false;
  (void)std::signal(SIGINT, SIG_IGN);
  (void)std::signal(SIGTERM, [](int) { own = true; });
  const heard one = waited([](io::cancel_source& stop) {
    (void)::raise(SIGINT);
    (void)::raise(SIGTERM);
    stop.request_cancel();
  });
  CHECK(!one.first);
  CHECK(own);
  CHECK(handler_of(SIGINT) == SIG_IGN);
  CHECK(handler_of(SIGTERM) != SIG_DFL);
  (void)std::signal(SIGINT, SIG_DFL);
  (void)std::signal(SIGTERM, SIG_DFL);
}
