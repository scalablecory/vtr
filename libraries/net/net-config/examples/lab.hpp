// The laboratory that a fridge asks how cold to be: a machine of the office (net::testing::office)
// with a web server whose every page says 4, until it is told to close.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>
#include <vtr/net_config/testing/office.hpp>

class laboratory {
public:
  // At 10.0.0.77, which the office's name server knows as lab.example. `at` outlives it.
  explicit laboratory(vtr::net::testing::office& at) : office_(&at) {
    at.name_server.hosts[1] = {.name = "lab.example", .address = vtr::net::testing::addr(77)};
    at.loop.spawn(thank(at.add_machine(77), close_.token()));
  }
  // Nobody answers there from now on.
  void close() { close_.request_cancel(); }
  ~laboratory() { office_->finish(close_); }

private:
  static vtr::task<void> thank(vtr::net::stack& machine, vtr::io::cancel_token stop) {
    constexpr std::string_view answer =
        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n4\n";
    auto door = machine.tcp6_listen(80);
    while (auto guest = co_await door.accept(stop)) {
      std::array<std::byte, 1024> room;
      const auto heard = co_await guest->read(vtr::lease::borrow(room), stop);
      if (!heard.status || *heard.status == 0)
        continue;
      std::copy_n(reinterpret_cast<const std::byte*>(answer.data()), answer.size(), room.data());
      auto thanks = vtr::lease::borrow(room);
      thanks.commit(answer.size());
      (void)co_await guest->write(std::move(thanks), stop,
                                  vtr::io::write_option::flush_and_shutdown_write);
    }
  }

  vtr::net::testing::office* office_;
  vtr::io::cancel_source close_;
};
