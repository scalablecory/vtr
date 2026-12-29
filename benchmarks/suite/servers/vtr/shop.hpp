// The whole shop on a network: at one address, or at a second one by TLS too.
#pragma once

#include <string_view>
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

// Serves until `stop`, or until Ctrl-C.
template <class Network>
task<void> serve(Network& net, const options& asked, io::cancel_token stop = {}) {
  static constexpr answers says;
  static constexpr web::times patience{.silence = time::seconds(120)}; // the contract's
  services with(net, asked.servers);
  if (asked.listen_tls.empty()) {
    co_await web::serve<api>(net, with, says, web::at{asked.listen}, patience, stop);
    co_return;
  }
  co_await exec::when_any(
      stop,
      [&](io::cancel_token end) {
        return web::serve<api>(net, with, says, web::at{asked.listen}, patience, end);
      },
      [&](io::cancel_token end) {
        return web::serve<api>(
            net, with, says, web::at{asked.listen_tls}, patience,
            web::https{.credentials = web::from_files(asked.certificate, asked.key)}, end);
      });
}

} // namespace shop
