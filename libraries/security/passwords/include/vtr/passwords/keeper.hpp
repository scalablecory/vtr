// The passwords of a server's users (decision 0282): made into lines to keep, and checked at a
// login, while the server goes on with its other work.
//
//   constexpr auto cost = crypto::argon2_cost::small_machine();
//   passwords::keeper passwords(loop, cost, chance);         // one for the program
//   ...
//   const std::string line(co_await passwords.keep(typed));  // at the sign-up
//   ...
//   // At the login. `kept` is empty when nobody has that name.
//   const auto answer = co_await passwords.check({.typed = typed, .kept = kept});
//   if (!answer) co_return "wrong name or password";
//   if (answer.outdated()) { ... }                           // keep it again
//   // And let them in only if the name still has the line `kept`.
//
// An answer is about the line that was given. During an await the user may take another password or
// go, and somebody else may take the name: the guide's program (examples/club_door.cpp) looks
// again.
//
// What is kept, what the answers mean, and why a name that nobody has is asked about as well:
// vtr/crypto/password.hpp, whose calls do the same and let nothing else run meanwhile.
//
// A password is slow to check on purpose, so that whoever steals the lines cannot try many. So
// it is done here in slices of half a millisecond, between which the loop serves whatever is
// ready. One password is worked on at a time, and the others wait in a line, the first come
// first: with a cost of 0.03 s a core does some 30 in a second, and the 31st waits a second. This
// is the bound of a program on one core; it is not made better by letting them in together.
//
// The memory of one run is taken once, by the constructor, so that a login never fails for want of
// it: 19 MiB for small_machine(). In an image it is one piece of the page heap, whose pieces are
// powers of two: that cost takes 32 MiB there. Where that much is not in one piece the constructor
// throws std::bad_alloc, at the start and not at the first login. A machine with less gives a lower
// cost, or memory of its own by the other constructor. A line that was kept at a cost with more
// memory is still checked: its run takes that much for itself, and gives it back. New memory is
// slow, so its "no" takes longer than others', and the system takes it back in one go, for 256 MiB
// in some 20 ms, in which the loop stands still. A keeper that is given memory for the largest line
// that there is takes none.
//
// `typed` and `kept` are read before keep and check return their task: neither is copied, and
// they may go before the await ends. What is left of a password, 64 bytes from which words can be
// tried, is wiped when the task ends or goes. The program's own copy is the program's to wipe.
//
// Who no longer wants the answer asks with a cancel_token: a task in the line leaves it at the
// loop's next turn, and one at work stops at the next slice, wipes the memory and ends. A task may
// also be destroyed at any point; then the memory is wiped at once, in one go of some milliseconds.
// A check does not compile in exec::when_any or exec::first_answer, where a wrong password would
// win as an answer: whoever sees that the visitor has gone asks the token instead.
//
// Nothing here limits how often somebody guesses, nor how many may wait. Each that waits costs
// the frame of its task; a program that wants a limit asks waiting() first.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/password.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::passwords {

// Whether a login's password was right. It is false too when the caller's token stopped the check,
// so that nobody is let in by a check that was not made.
class [[nodiscard]] login_answer : public crypto::password_answer {
public:
  constexpr explicit login_answer(crypto::password_answer made) noexcept
      : password_answer(made), stopped_(false) {}
  // Stopped before there was an answer.
  constexpr login_answer() noexcept : password_answer(false, false), stopped_(true) {}
  [[nodiscard]] constexpr bool stopped() const noexcept { return stopped_; }

private:
  bool stopped_;
};

// Not copied and not moved. It outlives its tasks, and `ex` and `chance` outlive it.
class keeper {
public:
  // Takes the memory of a run, for all of them. `cost` is what new passwords are kept at: an
  // argon2_cost, or a weak_cost for one that is not enough(). Throws: `invalid_argument` as
  // crypto::keep_password for the cost; std::bad_alloc when the memory is not there.
  template <random::entropy_source E>
  keeper(exec::executor& ex, const crypto::detail::accepted_cost& cost, E& chance)
      : keeper(ex, cost, chance, room(crypto::detail::cost_for_lines(cost).cost.blocks())) {}
  // The same in the caller's memory, which holds nothing else meanwhile and outlives the keeper.
  // Throws: `invalid_argument` for the cost; `out_of_space` for fewer than cost.blocks().
  template <random::entropy_source E>
  keeper(exec::executor& ex, const crypto::detail::accepted_cost& cost, E& chance,
         std::span<crypto::argon2_block> memory)
      : keeper(ex, cost, chance, room(memory)) {
    if (memory.size() < crypto::detail::cost_for_lines(cost).cost.blocks())
      raise<out_of_space>(errc::no_space);
  }
  keeper(const keeper&) = delete;
  keeper& operator=(const keeper&) = delete;
  ~keeper() {
    if (waiting_ != 0)
      vtr::panic("a passwords::keeper was destroyed before its tasks");
  }

  // The line to keep for a new password. The call throws, before there is a task:
  // `invalid_argument` for no password (`error::empty_passphrase`); `io_failure`
  // (`error::entropy_failure`) when `chance` cannot deliver.
  [[nodiscard]] task<crypto::kept_password> keep(crypto::input typed) {
    return work<crypto::kept_password>(crypto::password_making(typed, cost_, chance_), {});
  }
  // The same until `stop`: nothing when that came first.
  [[nodiscard]] task<std::optional<crypto::kept_password>> keep(crypto::input typed,
                                                                io::cancel_token stop) {
    return work<std::optional<crypto::kept_password>>(
        crypto::password_making(typed, cost_, chance_), stop);
  }

  // Whether `typed` is the password for which `kept` was made; for a name that nobody has, an
  // empty `kept`, which is never right. With `stop`, no, and stopped(), when that came first.
  // The call throws, before there is a task: `malformed_data` for a line that is neither empty
  // nor a kept password (`error::not_a_kept_password`), or one that asks for too much
  // (`error::kept_too_costly`). The await throws std::bad_alloc when the line needs more memory
  // than the keeper has, and there is none.
  [[nodiscard]] task<login_answer> check(crypto::login&& what, io::cancel_token stop = {}) {
    return work<login_answer>(crypto::password_checking(static_cast<crypto::login&&>(what), cost_),
                              stop);
  }

  // How many tasks of keep and check have begun and not ended: the one at work, and the line.
  [[nodiscard]] std::size_t waiting() const noexcept { return waiting_; }

  // How long one slice is: long enough that going round the loop costs nothing against it, and
  // short enough for a program that plays sound or answers a drive.
  static constexpr time::duration slice = time::microseconds(500);

private:
  // Blocks for one run, uninitialized: from the page heap, or the caller's.
  class room {
  public:
    explicit room(std::uint64_t blocks) : bytes_(bytes_of(blocks)) {
      void* const got = alloc::pages::allocate(bytes_, alignof(crypto::argon2_block));
      if (got == nullptr)
        throw std::bad_alloc();
      blocks_ = {static_cast<crypto::argon2_block*>(got), static_cast<std::size_t>(blocks)};
    }
    explicit room(std::span<crypto::argon2_block> callers) noexcept : blocks_(callers) {}
    room(room&& from) noexcept : blocks_(from.blocks_), bytes_(std::exchange(from.bytes_, 0)) {}
    room& operator=(room&&) = delete;
    ~room() {
      if (bytes_ != 0)
        alloc::pages::deallocate(blocks_.data(), bytes_, alignof(crypto::argon2_block));
    }
    [[nodiscard]] std::span<crypto::argon2_block> blocks() const noexcept { return blocks_; }

  private:
    static std::size_t bytes_of(std::uint64_t blocks) {
      if (blocks > alloc::max_request / sizeof(crypto::argon2_block))
        throw std::bad_alloc();
      return static_cast<std::size_t>(blocks) * sizeof(crypto::argon2_block);
    }
    std::span<crypto::argon2_block> blocks_;
    std::size_t bytes_ = 0; // to give back; 0 for the caller's
  };

  // One more in waiting(), while it lives.
  class counted {
  public:
    explicit counted(std::size_t& count) noexcept : count_(&count) { ++count; }
    counted(const counted&) = delete;
    counted& operator=(const counted&) = delete;
    ~counted() { --*count_; }

  private:
    std::size_t* count_;
  };

  template <random::entropy_source E>
  keeper(exec::executor& ex, const crypto::detail::accepted_cost& cost, E& chance, room&& memory)
      : ex_(&ex), line_(ex), chance_(chance), cost_(crypto::weak_cost{cost.cost}),
        memory_(std::move(memory)) {
    random::refuse_predictable<E>(); // here, where its type is still known
  }

  // Makes steps for one slice; whether `step` said that it is done. The clock is read often, as a
  // slow machine takes long for a step. A simulated clock stands still meanwhile, so the steps are
  // counted too.
  template <class Step>
  bool one_slice(Step step) noexcept {
    constexpr std::uint32_t blocks = 8;
    constexpr int most_steps = 512;
    const time::instant end = ex_->now() + slice;
    for (int i = 0; i < most_steps; ++i) {
      if (step(blocks))
        return true;
      if (ex_->now() >= end)
        break;
    }
    return false;
  }

  // Erases a password_making or password_checking when the work ends: a coroutine's own argument
  // stays as long as somebody holds the ended task.
  template <class Work>
  struct erased_at_end {
    std::optional<Work>& work;
    ~erased_at_end() { work.reset(); }
  };

  // What the call gives that does `given`: a password_making or a password_checking.
  template <class Out, class Work>
  task<Out> work(Work given, io::cancel_token stop) {
    return in_slices<Out, Work>(std::move(given), stop);
  }
  template <class Out, class Work>
  task<Out> in_slices(std::optional<Work> given, io::cancel_token stop) {
    const erased_at_end<Work> end{given};
    Work& work = *given;
    const counted here(waiting_);
    const auto mine = co_await line_.lock(stop);
    if (!mine || stop.requested()) // a line that is empty lets it in all the same
      co_return stopped<Out>();
    std::optional<room> larger;
    if (work.blocks() > memory_.blocks().size())
      larger.emplace(work.blocks());
    const auto memory = larger ? larger->blocks() : memory_.blocks();
    for (bool more = true; more;) {
      crypto::argon2id_run run(work.start(), memory);
      bool filled = false;
      while (!filled && !stop.requested()) {
        filled = one_slice([&](std::uint32_t blocks) noexcept { return run.fill(blocks); });
        co_await ex_->yield();
      }
      more = filled && work.take(run);
      while (!one_slice([&](std::uint32_t blocks) noexcept { return run.wipe(blocks); }))
        co_await ex_->yield();
      if (!filled)
        co_return stopped<Out>();
    }
    co_return Out(work.result());
  }
  template <class Out>
  static Out stopped() noexcept {
    if constexpr (std::is_same_v<Out, crypto::kept_password>)
      vtr::panic("passwords::keeper: stopped without a token");
    else
      return Out();
  }

  exec::executor* ex_;
  sync::mutex line_;
  random::entropy_ref chance_;
  crypto::detail::accepted_cost cost_;
  room memory_;
  std::size_t waiting_ = 0;
};

} // namespace vtr::passwords
