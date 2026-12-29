// The whole shop, a program for every core: at one address, or at a second one by TLS too.
//
//   shop::post_office others;
//   net::run_on_every_core([](auto& net, auto&... all) { return shop::serve(net, all...); },
//                          net::one_each<shop::services>(asked.servers), others, asked);
#pragma once

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

#include "answers.hpp"
#include "calls.hpp"
#include "services.hpp"

namespace shop {

struct options {
  std::string_view listen, listen_tls; // "127.0.0.1:8080"; the second may be empty
  std::string_view certificate, key;   // the PEM files for it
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

// Serves on this core until Ctrl-C. `with` is the core's own, `others` and `asked` are for all.
template <class Network>
task<void> serve(Network& net, services& with, post_office& others, const options& asked) {
  static constexpr answers says;
  static constexpr web::times patience{.silence = time::seconds(120)}; // the contract's
  const auto counting = [&](io::cancel_token end) {
    return with.counting.answer(others, [&with] { return with.counted(); }, end);
  };
  const auto open_at = [&](std::string_view address, auto... how) {
    return web::serve<api>(net, with, others, says, web::at{address}, patience, std::move(how)...);
  };
  const auto plain = [&](io::cancel_token end) { return open_at(asked.listen, end); };
  const auto secure = [&](io::cancel_token end) {
    return open_at(asked.listen_tls,
                   web::https{.credentials = web::from_files(asked.certificate, asked.key)}, end);
  };
  if (asked.listen_tls.empty())
    co_await exec::when_any(counting, plain);
  else
    co_await exec::when_any(counting, plain, secure);
}

} // namespace shop
