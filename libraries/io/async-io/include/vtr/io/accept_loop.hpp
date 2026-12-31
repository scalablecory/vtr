// One accept loop for every server (http's and http2's serve, the web hosts' HTTPS and bulk
// services, the HTTPS example): accept, the failure path (accept_gate), and what each
// server does differently, its admission, in a policy (accept_policy).
//
//   co_await io::accept_loop(listener, timers, policy, stop);
//
// For each accepted stream the loop calls policy.admit(stream, stop), which either hands
// the stream to a task of the server's (moved into its frame: true, or admission::taken)
// or leaves it with the loop, which closes it at once; a policy whose admit returns an
// admission may give a reply to write first (HTTP/1.1's busy 503), written under the
// policy's reply_timeout() so a client that does not read cannot hold the loop. Admission
// never waits (decision 0124): a connection past the server's limit, or whose task's frame
// or memory was refused, is answered at once (refused, replied to, closed) and counted by
// the policy.
//
// A failed accept goes to the policy's gate (accept_gate.hpp): stop, the next accept at
// once, a wait for a free descriptor, or the counted back-off. A listener that says when a
// descriptor is actually free (`descriptor_freed()`, a cancel_token fired each time one of
// its backend's descriptors is closed: io_uring defers the close of a descriptor that still
// has operations in the kernel) wakes the wait then, rather than at a connection's end,
// which comes before its descriptor is free.
//
// The policy is held in the loop's frame (it is passed by value; its members refer to the
// server's state, which must outlive the loop and every connection it started). Single
// core, as the loop and its connections.
#pragma once

#include <concepts>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/accept_gate.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>

namespace vtr::io {

// What a replying policy's admit did with an accepted stream (the header comment).
struct admission {
  bool taken = false; // the stream is a task's now (served, or closed gracefully by one)
  vtr::lease reply;   // not taken: written before the loop closes it (empty: closed at once)
};

// A server's admission and accounting, for accept_loop (the header comment):
//   admit(stream, stop): bool (true: a task took the stream) or admission; never waits.
//   gate(): the server's accept_gate; accept_errors(): its counter of failed accepts;
//   active(): its connections now (the gate waits for a close only with one open);
//   backoff(): the pause after a failure with no event to wait for.
// Optional: valid() (false: the loop returns at once, accepting nothing); with an
// admission, reply_timeout(), the bound on writing the reply. The loop calls admit from one
// place: a policy marks it [[gnu::always_inline]], so it costs what the code did inline in
// a loop of its own (a call out of the coroutine costs a prologue and spills). The policy
// stays trivially copyable (references and numbers): a member with a destructor gives it an
// out-of-line move and destructor in the loop's frame.
template <class P, class Stream>
concept accept_policy = requires(P& p, const P& cp, Stream& s, cancel_token stop) {
  requires std::same_as<decltype(p.admit(s, stop)), bool> ||
               std::same_as<decltype(p.admit(s, stop)), admission>;
  { p.gate() } noexcept -> std::same_as<accept_gate&>;
  { p.accept_errors() } noexcept -> std::same_as<std::uint64_t&>;
  { cp.active() } noexcept -> std::convertible_to<std::uint64_t>;
  { cp.backoff() } noexcept -> std::same_as<time::duration>;
};

// Whether `P` answers a stream it does not take with a reply (its admit returns admission).
template <class P, class Stream>
concept replying_policy =
    accept_policy<P, Stream> && requires(P& p, const P& cp, Stream& s, cancel_token stop) {
      { p.admit(s, stop) } -> std::same_as<admission>;
      { cp.reply_timeout() } noexcept -> std::same_as<time::duration>;
    };

// Turns Nagle's algorithm off on a stream that has the option (a system's socket begins with
// it on): the end of a response would wait for the peer, whatever its write says (decision
// 0293). For policies, on the streams they admit.
template <class Stream>
void no_delay(Stream& stream) noexcept {
  if constexpr (requires { stream.set_nodelay(true); })
    stream.set_nodelay(true);
}

// The token that wakes a wait for a free descriptor: the listener's descriptor_freed() when
// it has one (the header comment), else the gate's connection ends.
template <class Listener>
[[gnu::always_inline]] inline cancel_token descriptor_wake(Listener& listener,
                                                           accept_gate& gate) noexcept {
  if constexpr (requires {
                  { listener.descriptor_freed() } noexcept -> std::same_as<cancel_token>;
                })
    return listener.descriptor_freed();
  else
    return gate.connection_ends();
}

// The loop of the header comment, until `stop` or the listener's end (closed).
// Throws what the listener's accept and the policy's admit throw.
template <stream_listener Listener, timer_service Timers, class Policy>
  requires accept_policy<Policy, typename Listener::stream_type>
vtr::task<void> accept_loop(Listener& listener, Timers& timers, Policy policy, cancel_token stop) {
  if constexpr (requires { policy.valid(); }) {
    if (!policy.valid())
      co_return;
  }
  while (!stop.requested()) {
    auto accepted = co_await listener.accept(stop);
    if (!accepted) {
      if (!co_await policy.gate().after(accepted.error(), timers, policy.backoff(), policy.active(),
                                        policy.accept_errors(), stop,
                                        descriptor_wake(listener, policy.gate())))
        co_return;
      continue;
    }
    if constexpr (replying_policy<Policy, typename Listener::stream_type>) {
      admission a = policy.admit(*accepted, stop);
      if (a.taken)
        continue;
      if (!a.reply.empty()) {
        cancel_source src;
        typename Timers::deadline dl(timers, src, timers.now() + policy.reply_timeout());
        (void)co_await accepted->write(std::move(a.reply), src.token());
      }
    } else {
      if (policy.admit(*accepted, stop))
        continue;
    }
    // Not always orderly: a request already received and left unread turns the close into
    // a reset (RFC 9293 3.10.4); a policy that lingers moves the close into a task.
    accepted->close();
  }
}

} // namespace vtr::io
