// How a driver's serve has several datagrams on their way, over a socket whose sends cost less
// together (io::together_datagram_socket). It begins a send and makes the next datagram, for this
// connection and the next one, and waits only when all places are taken. So the system gets them
// in one call, with the receive behind them.
//
// What a connection sees is the same as without it: its turn is over when the last of its
// datagrams has its answer, and only then is its handler told (`missed`, `sent`) and may the
// connection have another turn. It is the others' turns that go on meanwhile.
//
//  A send ends                     | what happens
//  --------------------------------|-----------------------------------------------------------
//  the socket had no room          | the connection keeps its turn, and the driver holds on for
//                                  | 1 to 16 ms, as after one send; its later datagrams may
//                                  | have gone, which QUIC takes as a loss on the way. The first
//                                  | refusal comes when up to 16 are made, not one: all of them
//                                  | count against the congestion window, and before a client has
//                                  | proved its address against three times what it sent
//  it was refused for good         | `missed`, as after one send
//  the connection is gone, or its  | the seat doesn't name this turn, or the slot has another
//  slot has a new client           | connection or none: nobody is told of it. When it was the
//                                  | last of all, the handler hears that (`all_sent`)
//  the driver waits for it         | the driver goes on: all places were taken, the pool was
//                                  | empty, or serve ends
//  its connection's turn came      | the connection is ready again (seat::again), and the
//  meanwhile                       | driver's wait ends
//  the stop takes it back          | as without room, and serve ends with the last answer: a
//                                  | socket that never ends a send holds it no longer. Who
//                                  | stops a server for having said all asks sends_pending()
//
// A server that is quiet holds no buffer here: one is taken when a datagram is made, and the
// socket gives it back. Each place has a coroutine, made when it is first needed and kept until
// serve ends. Without memory for one the datagram is sent and waited for, as without places.
//
// serve destroys them in its own frame. When that is destroyed early, each send is abandoned: the
// socket has the buffer, and gives it back when the system is done with it.
//
// For quic::driver only.
#pragma once

#include <array>
#include <bit>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/quic/adapter.hpp> // IWYU pragma: keep

namespace vtr::quic {

template <io::datagram_socket Socket, io::timer_service Timers, class Frames>
template <class Handler>
class driver<Socket, Timers, Frames>::together {
public:
  // How many are on their way at most.
  static constexpr unsigned most = 16;

  // All three outlive it, and `stop` is serve's.
  together(driver& by, endpoint& ep, Handler& handler, io::cancel_token stop) noexcept
      : by_(by), ep_(ep), handler_(handler), stop_(stop) {
    for (connection* const c : ep.slots()) // a serve that was destroyed may have left a turn there
      if (c != nullptr)
        endpoint::seat_of(*c).sending = 0;
  }
  together(const together&) = delete;
  together& operator=(const together&) = delete;
  ~together() {
    for (unsigned i = 0; i < made_; ++i)
      places_[i].carrier.destroy();
    by_.on_the_way_ = 0;
  }

  [[nodiscard]] bool any() const noexcept { return by_.on_the_way_ != 0; }
  [[nodiscard]] bool full() const noexcept { return by_.on_the_way_ == most; }
  // Whether datagrams of its last turn are on their way: then it has no other turn now, and is
  // ready again with the answer to the last of them. The driver goes on with who is ready.
  [[nodiscard]] static bool puts_off(connection& c) noexcept {
    detail::seat& seat = endpoint::seat_of(c);
    if (seat.sending == 0)
      return false;
    seat.again = true;
    return true;
  }

  // Waits until one more has ended. There is one: with none the driver would come back here for
  // ever, without a turn for anybody.
  struct one_ended {
    together& of;
    [[nodiscard]] bool await_ready() const noexcept {
      VTR_ASSERT(of.any());
      return false;
    }
    void await_suspend(std::coroutine_handle<> driver) const noexcept { of.waiter_ = driver; }
    void await_resume() const noexcept {}
  };

  // Begins to send a datagram of the connection whose turn it is, when not full(). False without
  // memory for that: `out` is as it was, and the caller sends it and says how it ended
  // (sent_alone).
  [[nodiscard]] bool begin(connection& c, vtr::lease& out, const endpoint_type& to) noexcept {
    if (turn_ == no_turn)
      open_turn(c);
    if (idle_ == 0 && !make_place()) [[unlikely]]
      return false;
    place& p = places_[static_cast<std::size_t>(std::countr_zero(idle_))];
    idle_ &= static_cast<std::uint16_t>(idle_ - 1);
    p.turn = turn_;
    p.out = std::move(out);
    p.to = to;
    ++turns_[turn_].left;
    ++by_.on_the_way_;
    p.carrier.resume(); // to where the send waits, or round to the next
    return true;
  }
  void sent_alone(taken how) noexcept {
    ++turns_[turn_].left;
    ended(turn_, how);
  }
  // Whether the socket had no room for one of this turn's: no other is made then.
  [[nodiscard]] bool held() const noexcept { return turn_ != no_turn && turns_[turn_].held; }

  // The connection's turn has made its last datagram.
  void turn_over(connection& c) noexcept {
    if (turn_ == no_turn) {
      tell(c, false);
      return;
    }
    const std::uint8_t number = std::exchange(turn_, no_turn);
    turns_[number].over = true;
    if (turns_[number].left == 0)
      finish(number);
  }

  // Of turns that ended since the driver last looked: the socket had no room, or had it.
  bool was_held = false, went = false;

  // Throws: what a send threw, for serve to hand on.
  void rethrow() {
    if (failure_) [[unlikely]]
      std::rethrow_exception(std::exchange(failure_, nullptr));
  }

private:
  static constexpr std::uint8_t no_turn = 0xff;
  static_assert(most <= 16, "idle_ has a bit for each");

  struct carrier {
    struct promise_type {
      VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t size, together& self,
                                                       auto&...) noexcept {
        return frame_try_allocate(size, self.by_.frames_.get());
      }
      static void operator delete(void* frame, std::size_t size) noexcept {
        frame_deallocate(frame, size);
      }
      static carrier get_return_object_on_allocation_failure() noexcept { return {}; }
      carrier get_return_object() noexcept {
        return {std::coroutine_handle<promise_type>::from_promise(*this)};
      }
      std::suspend_always initial_suspend() noexcept { return {}; }
      std::suspend_always final_suspend() noexcept { return {}; } // never reached
      void return_void() noexcept {}
      [[noreturn]] void unhandled_exception() noexcept {
        vtr::panic("quic: an exception escaped the send of a datagram");
      }
    };
    std::coroutine_handle<> handle;
  };
  // Room for one datagram on its way.
  struct place {
    std::coroutine_handle<> carrier; // suspended at its next errand, or in its send
    vtr::lease out;                  // for the carrier, which takes it at once
    endpoint_type to{};
    std::uint8_t turn = no_turn;
  };
  // One connection's turn, from its first datagram to the answer to its last. None has two.
  struct turn {
    connection* of = nullptr; // null: free
    std::uint32_t slot = 0;   // where the endpoint has it
    std::uint8_t left = 0;    // without an answer yet
    bool over = false, held = false, missed = false;
  };

  // A carrier's wait for its next errand, after it has said how the last one ended.
  struct next_errand {
    together& of;
    place& at;
    taken how;
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    // The driver may end, and destroy this carrier, as soon as it runs: so it runs last.
    [[nodiscard]] std::coroutine_handle<> await_suspend(std::coroutine_handle<>) const noexcept {
      together& all = of;
      all.idle_ |= static_cast<std::uint16_t>(1U << (&at - all.places_.data()));
      --all.by_.on_the_way_;
      all.ended(at.turn, how);
      const auto waiter = std::exchange(all.waiter_, {});
      return waiter ? waiter : std::noop_coroutine();
    }
    void await_resume() const noexcept {}
  };

  carrier carry(place& at) {
    for (;;) {
      taken how = taken::lost;
      try {
        how = co_await sending(by_, std::move(at.out), at.to, stop_);
      } catch (...) { // a converted socket's failure, which ends serve as after one send
        failure_ = std::current_exception();
        by_.end_wait();
      }
      co_await next_errand{*this, at, how};
    }
  }

  [[nodiscard]] bool make_place() noexcept {
    place& p = places_[made_];
    p.carrier = carry(p).handle;
    if (!p.carrier)
      return false;
    idle_ |= static_cast<std::uint16_t>(1U << made_);
    ++made_;
    return true;
  }

  void open_turn(connection& c) noexcept {
    // There is one: each that is taken has a datagram on its way, and a place is free.
    for (turn_ = 0; turns_[turn_].of != nullptr;)
      ++turn_;
    turns_[turn_] = {.of = &c, .slot = static_cast<std::uint32_t>(endpoint::slot_of(c))};
    endpoint::seat_of(c).sending = static_cast<std::uint8_t>(turn_ + 1);
  }

  // Whether the connection of this turn is still there, and the same one. A new one in its place
  // begins with a new seat, and no other turn gets this number before this one is finished.
  [[nodiscard]] bool there(std::uint8_t number) const noexcept {
    const turn& t = turns_[number];
    const auto slots = ep_.slots();
    return t.slot < slots.size() && slots[t.slot] == t.of &&
           endpoint::seat_of(*t.of).sending == number + 1;
  }

  void ended(std::uint8_t number, taken how) noexcept {
    turn& t = turns_[number];
    --t.left;
    t.missed |= how != taken::yes;
    if (how == taken::held) [[unlikely]] {
      t.held = true;
      if (there(number))
        t.of->datagram_held();
    }
    if (t.over && t.left == 0)
      finish(number);
  }

  void finish(std::uint8_t number) noexcept {
    const bool known = there(number);
    const turn t = std::exchange(turns_[number], {});
    (t.held ? was_held : went) = true;
    bool has_turn = t.held;
    if (known) {
      detail::seat& seat = endpoint::seat_of(*t.of);
      seat.sending = 0;
      has_turn |= std::exchange(seat.again, false);
      if (has_turn)
        ep_.ready(*t.of); // before `sent`, which may ask whether anybody has more to send
      tell(*t.of, t.missed);
    } else if (!any()) {
      if constexpr (requires { handler_.all_sent(); })
        handler_.all_sent();
    }
    if (has_turn)
      by_.end_wait(); // which was to last until a timer
  }

  void tell(connection& c, [[maybe_unused]] bool missed) noexcept {
    if constexpr (requires { handler_.missed(c); })
      if (missed) [[unlikely]]
        handler_.missed(c);
    if constexpr (requires { handler_.sent(c); })
      handler_.sent(c);
    ep_.settle(c);
  }

  driver& by_;
  endpoint& ep_;
  Handler& handler_;
  io::cancel_token stop_;
  std::coroutine_handle<> waiter_{}; // the driver, in one_ended
  std::exception_ptr failure_;       // the last that a send threw, until rethrow()
  std::array<place, most> places_{};
  std::array<turn, most> turns_{};
  std::uint16_t idle_ = 0;      // a bit for each place whose carrier waits for an errand
  std::uint8_t made_ = 0;       // places that have a carrier: the first ones
  std::uint8_t turn_ = no_turn; // whose datagrams are being made, once there is one
};

} // namespace vtr::quic
