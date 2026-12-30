// The whole shop, a program for every core: at one address, or at two more by TLS and HTTP/2.
//
//   shop::post_office others;
//   shop::techempower::cached_worlds rows(shop::techempower::rows);
//   net::run_on_every_core([](auto& net, auto&... all) { return shop::serve(net, all...); },
//                          net::one_each<shop::services>(asked.servers), others, rows, asked);
#pragma once

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

#include "answers.hpp"
#include "calls.hpp"
#include "services.hpp"

namespace shop {

struct options {
  std::string_view listen; // "127.0.0.1:8080"
  // Two more addresses, or empty: HTTP/1.1 and HTTP/2 by TLS, on one core with HTTP/3 beside them,
  // and the first two without TLS.
  std::string_view listen_tls, listen_h2c;
  std::string_view certificate, key; // the PEM files for it
  places servers;
};

// Why the shop cannot run on so many cores, each of which needs a connection to PostgreSQL. Empty
// when it can.
inline std::string too_few_connections(std::uint32_t most, std::uint32_t cores) {
  if (most >= cores)
    return {};
  return std::format("--connections {} is fewer than its {} processors: give at least {}, or "
                     "start it with fewer, as in: taskset -c 0-{} shop ...",
                     most, cores, cores, most - 1);
}

// In the place of an address that was not given.
inline task<void> nothing_until(exec::executor& loop, io::cancel_token end) {
  sync::event never(loop);
  (void)co_await never.wait(end);
}

// Serves on this core until Ctrl-C. `with` is the core's own, the others are for all.
template <class Network>
task<void> serve(Network& net, services& with, post_office& others,
                 techempower::cached_worlds& rows, const options& asked) {
  static constexpr answers says;
  static constexpr web::times patience{.silence = time::seconds(120)}; // the contract's
  const auto counting = [&](io::cancel_token end) {
    return with.counting.answer(others, [&with] { return with.counted(); }, end);
  };
  const auto plain = [&](io::cancel_token end) {
    return web::serve<api>(net, with, others, rows, says, web::at{asked.listen}, patience, end);
  };
  const auto secure = [&](io::cancel_token end) {
    if (asked.listen_tls.empty())
      return nothing_until(net.loop(), end);
    const auto speaks = [&](auto... versions) {
      return web::serve<api>(
          net, with, others, rows, says, web::at{asked.listen_tls}, patience, versions...,
          web::https{.credentials = web::from_files(asked.certificate, asked.key)}, end);
    };
    // web::h3 serves on one core so far.
    return net.core().count() == 1 ? speaks(web::h2{}, web::h3{}) : speaks(web::h2{});
  };
  const auto clear = [&](io::cancel_token end) {
    if (asked.listen_h2c.empty())
      return nothing_until(net.loop(), end);
    return web::serve<api>(net, with, others, rows, says, web::at{asked.listen_h2c}, patience,
                           web::h2{}, end);
  };
  co_await exec::when_any(counting, plain, secure, clear);
}

} // namespace shop
