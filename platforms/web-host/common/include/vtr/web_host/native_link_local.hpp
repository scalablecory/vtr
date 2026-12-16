// The native stack's part for web::link_local (decision 0112), which the UEFI host's and the
// twin's parts (<vtr/web_host/host_link_local.hpp>) build on: a linklocal::agent over the
// stack, started when the stack has had no lease for the option's `after` and stopped when
// one arrives.
//
// The host tells the part of each lease change through address_changed() (the UEFI host's
// DHCP hook, the twin's simulated lease); the part reads the stack's interface then: an
// address outside 169.254/16 is a lease. Phases:
//   leased     waiting for the lease to go (no timer armed)
//   fallback   no lease: waiting `after` for one
//   claiming   the agent runs until a lease arrives; it binds an address and replaces one
//              the stack loses
// A lease that arrives while the agent runs stops it, and the agent's unbind leaves the
// lease alone (net::link_local_host_adapter). Each address the agent binds or drops, each
// it loses, and each a lease replaces is told to watch()'s function with what happened
// (link_local_change); the host prints and logs it, and points all but `leased` (the
// lease's hook has done it) at every part's address_changed (mDNS answers with the new
// address, NTP and HTTPS read it again); the part's own address_changed ignores those, as
// they are not leases.
//
// The stack has one address-lost hook: the part takes it and passes a loss to the agent
// while it holds the address, and to `forward` (the DHCP client's address_lost, on the UEFI
// host) otherwise.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/web_host/link_local_option.hpp>

namespace vtr::web_host {

// The part's counters, beside the engine's (agent().state().stats()).
struct link_local_stats {
  std::uint64_t fallbacks = 0; // times `after` passed with no lease and the agent started
  std::uint64_t leases = 0;    // times a lease stopped a running agent
};

// The part (the header comment). Neither copied nor moved: the stack's hook and the agent's
// host point at it.
class native_link_local {
public:
  // Where run() is (the header comment's phases).
  enum class phase : std::uint8_t { leased, fallback, claiming };

  // `st` and `ex` must outlive the part; `key` from the host's entropy. `forward`, when not
  // null, takes the stack's address losses that are not the link-local address's.
  // Throws: invalid_argument (`invalid_argument`) when `option.after` is negative.
  native_link_local(net::stack& st, exec::executor& ex, const web::link_local& option,
                    random::key key, void (*forward)(void*) noexcept = nullptr,
                    void* forward_ctx = nullptr)
      : stack_(&st), ex_(&ex), after_(option.after), host_(st, *this),
        agent_(ex, host_, {.seed = key, .mac = st.mac()}), forward_(forward),
        forward_ctx_(forward_ctx) {
    if (option.after.ns < 0)
      vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
    st.set_address_lost_hook(&lost_hook, this);
  }
  native_link_local(const native_link_local&) = delete;
  native_link_local& operator=(const native_link_local&) = delete;

  // Points the part's address changes at `fn(ctx, change)` (the header comment). Once,
  // before run.
  void watch(void (*fn)(void*, link_local_change) noexcept, void* ctx) noexcept {
    changed_ = fn;
    changed_ctx_ = ctx;
  }

  // The host's hook after a lease change (or any address change: the part reads the stack).
  // A lease that arrives while the agent holds an address replaces it (`leased`).
  void address_changed() noexcept {
    const bool lease = leased();
    if ((phase_ == phase::leased) != lease) {
      if (lease && phase_ == phase::claiming && !address().is_any())
        tell({link_local_event::leased, address()});
      wake();
    }
  }

  // Until `stop`: the phases of the header comment. A link-local address held at `stop` is
  // dropped.
  vtr::task<void> run(io::cancel_token stop);

  [[nodiscard]] phase current() const noexcept { return phase_; }
  [[nodiscard]] const link_local_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const linklocal::engine& engine() const noexcept { return agent_.state(); }
  // The link-local address bound now, or unspecified.
  [[nodiscard]] io::ipv4_address address() const noexcept {
    return agent_.state().current() == linklocal::state::bound ? agent_.state().address()
                                                               : io::ipv4_address{};
  }
  // The executor's clock (a host part's console line).
  [[nodiscard]] time::instant now() const noexcept { return ex_->now(); }

private:
  // The stack's adapter, telling the part of each bind and unbind.
  struct notifying_host : net::link_local_host_adapter {
    notifying_host(net::stack& st, native_link_local& part) noexcept
        : link_local_host_adapter(st), owner(&part) {}
    void bind(io::ipv4_address address) noexcept {
      link_local_host_adapter::bind(address);
      owner->tell({link_local_event::bound, address});
    }
    void unbind() noexcept {
      const io::ipv4_address held = bound();
      const bool had = stack_has(held);
      link_local_host_adapter::unbind();
      if (had)
        owner->tell({link_local_event::dropped, held});
    }
    [[nodiscard]] bool stack_has(io::ipv4_address address) const noexcept {
      return !address.is_any() && owner->stack_->interface().address == address;
    }
    native_link_local* owner;
  };
  using agent_type = linklocal::agent<exec::executor, notifying_host>;

  // A lease: an address outside 169.254/16.
  [[nodiscard]] bool leased() const noexcept {
    const io::ipv4_address now = stack_->interface().address;
    return !now.is_any() && !linklocal::is_link_local(now);
  }
  void wake() noexcept {
    if (wake_ != nullptr)
      wake_->request_cancel();
  }
  void tell(link_local_change change) const noexcept {
    if (changed_ != nullptr)
      changed_(changed_ctx_, change);
  }
  static void lost_hook(void* self) noexcept {
    auto* part = static_cast<native_link_local*>(self);
    if (part->phase_ == phase::claiming &&
        part->agent_.state().current() == linklocal::state::bound) {
      const io::ipv4_address gone = part->address();
      part->agent_.lost();
      part->tell({link_local_event::lost, gone}); // gone until the agent binds the next
    } else if (part->forward_ != nullptr) {
      part->forward_(part->forward_ctx_);
    }
  }

  net::stack* stack_;
  exec::executor* ex_;
  time::duration after_;
  notifying_host host_;
  agent_type agent_;
  void (*forward_)(void*) noexcept;
  void* forward_ctx_;
  void (*changed_)(void*, link_local_change) noexcept = nullptr; // watch()'s
  void* changed_ctx_ = nullptr;
  io::cancel_source* wake_ = nullptr; // run()'s current wait or agent run; wake() ends it
  phase phase_ = phase::fallback;     // run() changes it
  link_local_stats stats_{};
};

inline vtr::task<void> native_link_local::run(io::cancel_token stop) {
  while (!stop.requested()) {
    phase_ = leased() ? phase::leased : phase::fallback;
    io::linked_cancel_source woken(stop);
    wake_ = &woken.source();
    const time::instant until =
        phase_ == phase::leased ? time::instant::max() : ex_->now() + after_;
    co_await io::pause_until(*ex_, until, woken.token());
    wake_ = nullptr;
    if (stop.requested() || phase_ == phase::leased || woken.token().requested() || leased())
      continue; // woken: a lease came or went; look again
    ++stats_.fallbacks;
    phase_ = phase::claiming;
    io::linked_cancel_source claim(stop);
    wake_ = &claim.source();
    co_await agent_.run(claim.token());
    wake_ = nullptr;
    if (!stop.requested())
      ++stats_.leases;
  }
}

} // namespace vtr::web_host
