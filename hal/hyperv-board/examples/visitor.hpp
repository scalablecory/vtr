// Somebody else in the simulated office, who opens pages by their .local name: for the tests of the
// clipboard. It says what a browser would send, and knows no more of HTTP than that.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/time/time.hpp>

// Its tasks run on `at.loop`. Both outlive the program that they visit.
class visitor {
public:
  visitor(vtr::net::testing::office& at, const char* name, std::uint8_t number)
      : loop_(&at.loop), machine_(&at.add_machine(number)),
        names_(*machine_, at.loop, {.seed = {number, 1}, .hostname = name}) {
    machine_->configure({vtr::net::testing::addr(number), 24, {}});
    at.loop.spawn(names_.run(gone_.token()));
  }
  // Goes home, before the office closes.
  void leave() noexcept { gone_.request_cancel(); }

  // What `http://<host>/text` answers: the head and the body, or nothing after two seconds.
  vtr::task<std::optional<std::string>> read_text(const char* host) {
    return ask(host, "GET /text HTTP/1.1\r\nHost: " + std::string(host) +
                         "\r\nConnection: close\r\n\r\n");
  }
  vtr::task<std::optional<std::string>> put_text(const char* host, std::string_view json) {
    return ask(host, "PUT /text HTTP/1.1\r\nHost: " + std::string(host) +
                         "\r\nContent-Type: application/json\r\nContent-Length: " +
                         std::to_string(json.size()) + "\r\nConnection: close\r\n\r\n" +
                         std::string(json));
  }
  vtr::task<std::optional<std::string>> ask(const char* host, std::string request) {
    vtr::io::cancel_source late;
    const vtr::exec::executor::deadline limit(*loop_, late, loop_->now() + vtr::time::seconds(2));
    const auto where = co_await names_.find(host, vtr::time::seconds(2), late.token());
    if (!where)
      co_return std::nullopt;
    try { // machine_name on a net::stack asks over IPv4 alone
      auto to = co_await machine_->tcp_connect({where->v4(), 80}, late.token());
      if (!to)
        co_return std::nullopt;
      auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(request)));
      out.commit(static_cast<std::uint32_t>(request.size()));
      const auto sent =
          co_await to->write(std::move(out), late.token(), vtr::io::write_option::flush);
      if (!sent.status)
        co_return std::nullopt;
      std::string heard;
      std::array<std::byte, 2048> room;
      while (true) {
        const auto got = co_await to->read(vtr::lease::borrow(room), late.token());
        if (!got.status)
          co_return std::nullopt;
        if (*got.status == 0)
          co_return heard;
        heard.append(reinterpret_cast<const char*>(room.data()), *got.status);
      }
    } catch (const vtr::failure&) { // refused, or cut off
      co_return std::nullopt;
    }
  }

private:
  vtr::exec::executor* loop_;
  vtr::net::stack* machine_;
  vtr::net::machine_name<> names_;
  vtr::io::cancel_source gone_;
};
