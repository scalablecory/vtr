// A task awaits what other threads send (decision 0283): a sensor whose library blocks, a
// sound driver that calls from a thread of its own.
//
//   sync::mailbox<reading> readings(here); // exec::program, or the network of net::run
//   readings.start([](auto& out) {         // on a thread of its own
//     thermometer probe("/dev/ttyUSB0");   // may block, and may throw
//     while (out.send(probe.next())) {     // false: nobody listens any more
//     }
//   });
//   while (const auto now = co_await readings.receive()) // until the thread is done
//     draw(*now);
//
// A thread that somebody else made gets a sender. It is made here, before that thread begins,
// and given to it:
//
//   driver.on_block([out = levels.make_sender()](const block& heard) {
//     if (out.try_send(loudness(heard)) == sync::send_outcome::full) // never waits
//       ++left_out;
//   });
//
// The box holds N values; all but the senders belongs to the thread of its loop. When it goes
// it says first that nobody listens, then waits for the threads that it started. One whose
// work blocks for good in somebody's library holds the program there, and nothing can end
// that; a line on the standard error says so after three seconds.
//
// Between tasks of one loop use sync::channel. In a simulation (sim::world) there are no
// threads: a task takes a sender and calls try_send, and start() panics.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/quiet_timer.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sync/detail/listener.hpp>
#include <vtr/sync/detail/mail.hpp>
#include <vtr/sync/detail/threads.hpp>

namespace vtr::sync {

// See the top of this file. It allocates when it is made, the block that it shares with its
// senders and one coroutine frame, and nothing for a value.
template <class T, std::size_t N = 64>
class mailbox {
  using mail = detail::mail<T, N, detail::listener>;

public:
  // `here` outlives the box: an exec::program or a network. Throws: out_of_space, and what the
  // doorbell of its ring or port throws.
  template <class Here>
  explicit mailbox(Here& here, detail::place made = detail::place::here())
      : mailbox(detail::loop_of(here), here, made) {}
  // An executor, and the ring or port that its loop sleeps in.
  template <class Machine>
  mailbox(exec::executor& ex, Machine& machine, detail::place made = detail::place::here())
      : ex_(&ex), made_(made), ear_(ex, machine, {this, &heard, &can_ring}) {
    mail_->opens(ear_);
  }
  mailbox(const mailbox&) = delete;
  mailbox& operator=(const mailbox&) = delete;
  // Panics when a task still waits in receive(). What nobody received is destroyed here.
  ~mailbox() {
    if (receiving_ != nullptr)
      vtr::panic("a mailbox is destroyed while a task waits for it");
    mail_->close();
    threads_.end("sync::mailbox", made_);
    mail_->drop_values();
    while (detail::fault* unread = mail_->take_fault()) {
      detail::say_unread(unread->why, made_);
      delete unread;
    }
  }

  // What a thread sends through: one for each thread, moved into it. It may outlive the box.
  // The end of the last one is the end of what receive() gives.
  class sender {
  public:
    sender(sender&& from) noexcept : mail_(std::exchange(from.mail_, nullptr)) {}
    sender& operator=(sender&&) = delete;
    ~sender() {
      if (mail_ != nullptr)
        mail_->sender_ends();
    }
    // Never waits. The value is taken only when it was `sent`.
    [[nodiscard]] send_outcome try_send(T& value) const noexcept {
      return shared().try_send(value);
    }
    [[nodiscard]] send_outcome try_send(T&& value) const noexcept {
      return shared().try_send(value);
    }
    // Waits for room; false when nobody listens any more. In a job of sync::workers, and on a
    // thread that another box started, it is false too when that work is asked to stop while
    // this box is full. A job can be asked only when its run() was given a stop: write
    // run(scope.token(), work), or it waits for ever once the task that receives has failed.
    // The value is taken only when it is true. On the loop's own thread, which alone makes
    // room, it panics when the box is full.
    [[nodiscard]] bool send(T& value) const noexcept { return shared().send(value); }
    [[nodiscard]] bool send(T&& value) const noexcept { return shared().send(value); }
    // A copy, of a value that stays with the caller.
    [[nodiscard]] send_outcome try_send(const T& value) const
      requires std::copy_constructible<T>
    {
      return try_send(T(value));
    }
    [[nodiscard]] bool send(const T& value) const
      requires std::copy_constructible<T>
    {
      return send(T(value));
    }
    // Whether nobody listens any more, for work that sends rarely.
    [[nodiscard]] bool closed() const noexcept { return shared().gone(); }

  private:
    friend mailbox;
    explicit sender(mail& to) noexcept : mail_(&to) { to.sender_begins(); }
    mail& shared() const noexcept {
      if (mail_ == nullptr) [[unlikely]]
        vtr::panic("this sender was moved away: each thread needs one of its own, from "
                   "mailbox::make_sender");
      return *mail_;
    }
    mail* mail_; // one of its holders; null once moved from
  };

  // On the thread of the box, before the thread that gets it begins; on another it panics.
  // Move it into the thread: [out = box.make_sender()] { ... }. One that stays here, and that
  // the thread uses by reference, keeps the box open: receive() then waits for ever when the
  // thread is done.
  [[nodiscard]] sender make_sender() noexcept {
    at_home();
    return sender(*mail_);
  }

  // Runs work(out), `out` a sender&, on a thread that the box owns. What it throws comes out of
  // receive(), after the values that it had sent; failures that nobody received are told on the
  // standard error when the box goes. Throws: out_of_space, when there is no thread or memory.
  template <class Work>
  void start(Work work) {
    static_assert(std::is_invocable_v<Work&, sender&>,
                  "mailbox::start: the work takes the sender, [](auto& out) { ... }");
    at_home();
    if (ear_.without_threads())
      vtr::panic("mailbox::start: a simulation has no threads. Let a task take a make_sender() "
                 "and call try_send");
    auto* one = new running<Work>(sender(*mail_), sender(*mail_), std::move(work), nullptr);
    try {
      one->spare = new detail::fault;
      threads_.start(&running<Work>::body, one); // the thread's now
    } catch (...) {
      delete one;
      throw;
    }
  }

  // One receive(): see there.
  class [[nodiscard]] receive_awaiter : io::cancel_registration {
  public:
    receive_awaiter(mailbox& box, io::cancel_token stop) noexcept : box_(&box), stop_(stop) {}
    receive_awaiter(const receive_awaiter&) = delete;
    receive_awaiter& operator=(const receive_awaiter&) = delete;
    ~receive_awaiter() {
      if (box_->receiving_ != this)
        return;
      box_->mail_->awake();
      box_->receiving_ = nullptr;
      box_->ex_->unpost(node_);
    }
    bool await_ready() noexcept {
      canceled_ = stop_.requested();
      return canceled_ || (!box_->mail_->fault_due() && box_->mail_->take(value_));
    }
    bool await_suspend(std::coroutine_handle<> waiter) noexcept {
      if (box_->receiving_ != nullptr)
        vtr::panic("two tasks receive from one mailbox at once");
      if (box_->mail_->sleep())
        return false;
      node_.handle = waiter;
      box_->receiving_ = this;
      stop_.register_callback(*this, &stopped);
      return true;
    }
    std::optional<T> await_resume() {
      if (box_->receiving_ == this) {
        unregister();
        box_->receiving_ = nullptr;
      }
      if (!canceled_ && !value_) {
        if (box_->mail_->fault_due())
          rethrow(box_->mail_->take_fault());
        box_->mail_->take(value_);
      }
      return std::move(value_);
    }

  private:
    friend mailbox;
    static void stopped(io::cancel_registration* registered) noexcept {
      auto& self = *static_cast<receive_awaiter*>(registered);
      if (self.node_.queued()) // it has something already
        return;
      self.canceled_ = true;
      self.box_->mail_->awake();
      self.box_->ex_->post(self.node_);
    }
    mailbox* box_;
    io::cancel_token stop_;
    exec::schedule_node node_{};
    bool canceled_ = false;
    std::optional<T> value_;
  };
  // The next value. Empty when `stop` came: what is in the box then stays there for the next
  // call. And empty when all senders have gone and nothing is left. Before the first sender it
  // waits, and an exec::program in which nothing else can happen then panics. One task at a
  // time; a second one that would wait panics. Throws: what the work of a start() threw; the
  // other threads go on, and it can be called again.
  receive_awaiter receive(io::cancel_token stop = {}) noexcept { return {*this, stop}; }

private:
  // What a thread of start() has of its own.
  template <class Work>
  struct running {
    sender own; // counts the thread, whatever the work does with `out`
    sender out;
    Work work;
    detail::fault* spare; // its own until it is used
    ~running() { delete spare; }
    static void body(void* with) noexcept {
      auto* self = static_cast<running*>(with);
      detail::fault* spare = std::exchange(self->spare, nullptr);
      const sender last = std::move(self->own);
      try {
        self->work(self->out);
      } catch (...) {
        spare->why = std::current_exception();
      }
      delete self; // what the work captured goes on the thread that used it
      if (spare->why)
        last.mail_->fail(*spare);
      else
        delete spare;
    }
  };
  static void rethrow(detail::fault* given) {
    const std::exception_ptr why = std::move(given->why);
    delete given;
    std::rethrow_exception(why);
  }
  void at_home() const noexcept {
    if (!mail_->at_home()) [[unlikely]]
      vtr::panic("mailbox::make_sender and start are called on the thread of the box: make the "
                 "sender before the thread begins, and give it to the thread");
  }
  static void heard(void* me) noexcept {
    auto& self = *static_cast<mailbox*>(me);
    if (self.mail_->heard() && !self.told_full_)
      self.full_.arm(self.ex_->now() + detail::when_standing_still().after);
    else if (!self.mail_->still_full())
      self.full_.disarm();
    receive_awaiter* waits = self.receiving_;
    if (waits != nullptr && !waits->node_.queued() && self.mail_->sleep())
      self.ex_->post(waits->node_);
  }
  static bool can_ring(void* me) noexcept { return static_cast<mailbox*>(me)->mail_->can_ring(); }
  static void full_for_long(void* me) noexcept {
    auto& self = *static_cast<mailbox*>(me);
    if (!self.mail_->still_full()) // room was made, and the bell has not told so yet
      return;
    self.told_full_ = true;
    detail::say_no_room(self.made_);
  }
  // The box's share of the block.
  struct share {
    mail* held = new mail;
    share() = default;
    share(const share&) = delete;
    share& operator=(const share&) = delete;
    ~share() { held->let_go(); }
    mail* operator->() const noexcept { return held; }
    mail& operator*() const noexcept { return *held; }
  };

  exec::executor* ex_;
  detail::place made_;
  share mail_;
  detail::listener ear_;
  receive_awaiter* receiving_ = nullptr; // the one that waits, or was woken and has not run
  bool told_full_ = false;               // the line of full_ has gone out, once for each box
  exec::quiet_timer full_{*ex_, this, &full_for_long}; // since a job without a stop waits
  detail::thread_group threads_;
};

} // namespace vtr::sync
