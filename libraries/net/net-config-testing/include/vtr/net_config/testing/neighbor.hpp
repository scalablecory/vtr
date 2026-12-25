// A machine with a name, and perhaps a service, on the office's network (office.hpp), which a
// test switches off and on.
#pragma once

#include <optional>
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
