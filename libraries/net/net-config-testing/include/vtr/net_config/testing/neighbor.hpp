// A machine with a name, and perhaps a service, on the office's network (office.hpp), which a
// test switches off and on.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// Made by office::add_neighbor, and on from then.
class neighbor {
public:
  // `service`, null for none, and its texts must outlive this.
  neighbor(stack& machine, exec::executor& loop, const random::key& seed, const char* name,
           const mdns::service* service)
      : machine_(&machine), loop_(&loop), configured_(machine.interface()) {
    const machine_name_config config{.seed = seed, .hostname = name};
    if (service != nullptr)
      names_.emplace(machine, loop, config, *service);
    else
      names_.emplace(machine, loop, config);
    switch_on();
  }
  neighbor(const neighbor&) = delete;
  neighbor& operator=(const neighbor&) = delete;

  // The others know its name again about a second later. It must have been off for a moment.
  void switch_on() {
    VTR_ASSERT(!running_);
    stop_.reset();
    machine_->configure(configured_);
    running_ = true;
    loop_->spawn(live());
  }
  // Says goodbye to the others and goes.
  void switch_off() noexcept { stop_.request_cancel(); }
  // Goes without a word: the others know nothing of it until its records' time is over.
  void pull_plug() noexcept {
    machine_->configure(ip::interface_config{});
    switch_off();
  }

  // Its name now, "printer-2" when another machine has "printer"; null without one.
  [[nodiscard]] const char* name() const noexcept { return names_->name(); }
  [[nodiscard]] io::ipv4_address address() const noexcept { return configured_.address; }
  // Whether its task lives: until a moment after it was switched off.
  [[nodiscard]] bool running() const noexcept { return running_; }
  // The machine itself, for a test that does more with it.
  [[nodiscard]] stack& machine() const noexcept { return *machine_; }

  // Somebody there asks the server `host`, "coffee.local": finds it, connects to its `port` over
  // IPv4, sends `words`, and gives all that it says until it hangs up. Nothing when no machine has
  // that name or nobody listens there, and when it breaks off or has not hung up within `limit`.
  // The office outlives this, and so does the task that awaits it. Throws: `invalid_argument` for
  // what is no name under .local.
  task<std::optional<std::string>> ask(std::string host, std::uint16_t port, std::string words,
                                       time::duration limit = time::seconds(2)) {
    io::cancel_source late;
    const exec::executor::deadline end(*loop_, late, loop_->now() + limit);
    const auto where = co_await names_->find(host.c_str(), limit, late.token());
    if (!where)
      co_return std::nullopt;
    try {
      auto to = co_await machine_->tcp_connect({where->v4(), port}, late.token());
      if (!to)
        co_return std::nullopt;
      auto out = lease::borrow(std::as_writable_bytes(std::span(words)));
      out.commit(static_cast<std::uint32_t>(words.size()));
      const auto sent = co_await to->write(std::move(out), late.token(), io::write_option::flush);
      if (!sent.status)
        co_return std::nullopt;
      std::string heard;
      std::array<std::byte, 2048> room;
      while (true) {
        const auto got = co_await to->read(lease::borrow(room), late.token());
        if (!got.status)
          co_return std::nullopt;
        if (*got.status == 0)
          co_return heard;
        heard.append(reinterpret_cast<const char*>(room.data()), *got.status);
      }
    } catch (const failure&) { // refused, or cut off
      co_return std::nullopt;
    }
  }

private:
  task<void> live() {
    co_await names_->run(stop_.token());
    running_ = false;
  }

  stack* machine_;
  exec::executor* loop_;
  ip::interface_config configured_;
  std::optional<machine_name<1>> names_;
  io::cancel_source stop_;
  bool running_ = false;
};

} // namespace vtr::net::testing
