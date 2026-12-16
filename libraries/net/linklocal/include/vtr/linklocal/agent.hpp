// The IPv4 link-local driver (RFC 3927, decision 0112): runs engine.hpp's state machine
// over a timer service and a host that sends the probes and configures the address. The
// host is the stack's side (netstack's `net::link_local_host_adapter`, or a test's model):
//
//   void probe(io::ipv4_address)   send one ARP probe; the first of a series starts it
//   bool conflict() const          the series saw the address claimed or probed by another
//   void probe_done()              end the series
//   void bind(io::ipv4_address)    configure the address (the stack announces and defends it)
//   void unbind()                  drop it
//
// The same probe calls as `dhcp::dhcp_host`. The host tells the agent through lost() when
// the stack gives the bound address up (its address-lost hook). Nothing here throws but
// the constructor; run() is one task with one frame for its whole life.
#pragma once

#include <concepts>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/linklocal/engine.hpp>

namespace vtr::linklocal {

// What the agent drives (the header comment).
template <class H>
concept host = requires(H& h, const H& ch, io::ipv4_address a) {
  h.probe(a);
  h.probe_done();
  { ch.conflict() } -> std::convertible_to<bool>;
  h.bind(a);
  h.unbind();
};

// The driver (the header comment). Neither copied nor moved: run()'s frame refers to it.
template <io::timer_service Timers, host Host>
class agent {
public:
  // `timers` and `host` must outlive the agent. Throws: `invalid_argument`
  // (`invalid_argument`) when `config` is not valid().
  agent(Timers& timers, Host& host, const engine_config& config)
      : timers_(&timers), host_(&host), engine_(config) {}
  agent(const agent&) = delete;
  agent& operator=(const agent&) = delete;

  // Claims an address and keeps one until `stop`: probes candidates until one is free,
  // binds it, and claims another when lost() reports it gone. At `stop` it ends a probe
  // series in progress or unbinds the bound address, and returns. Run again after it
  // returns, it starts with the address it held (or was probing). One run at a time.
  vtr::task<void> run(io::cancel_token stop);

  // The stack gave the bound address up to another host (RFC 3927 2.5): run() claims the
  // next candidate. From the host's address-lost hook, on the agent's core; ignored when
  // nothing is bound.
  void lost() noexcept {
    lost_ = true;
    if (waiting_ != nullptr)
      waiting_->request_cancel();
  }

  [[nodiscard]] const engine& state() const noexcept { return engine_; }

private:
  Timers* timers_;
  Host* host_;
  engine engine_;
  bool lost_ = false;                    // set by lost(), taken by run()
  io::cancel_source* waiting_ = nullptr; // run()'s current wait; lost() ends it
};

template <io::timer_service Timers, host Host>
vtr::task<void> agent<Timers, Host>::run(io::cancel_token stop) {
  lost_ = false;
  engine_.start(timers_->now());
  while (!stop.requested()) {
    if (lost_) {
      lost_ = false;
      engine_.lost(timers_->now());
    }
    // The engine reads the verdict only while its series runs.
    const action next = engine_.step(timers_->now(), host_->conflict());
    switch (next.what) {
    case action::kind::probe:
      host_->probe(next.address);
      break;
    case action::kind::retry:
      host_->probe_done();
      break;
    case action::kind::bind:
      host_->probe_done();
      host_->bind(next.address);
      break;
    case action::kind::none:
      break;
    }
    io::linked_cancel_source woken(stop);
    waiting_ = &woken.source();
    co_await io::pause_until(*timers_, next.next, woken.token());
    waiting_ = nullptr;
  }
  if (engine_.stop())
    host_->unbind();
  else
    host_->probe_done();
}

} // namespace vtr::linklocal
