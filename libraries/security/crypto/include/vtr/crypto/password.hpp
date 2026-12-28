// A user's password as a program keeps it, and its check at a login (decision 0282):
//
//   constexpr auto cost = crypto::argon2_cost::small_machine();
//   user.password = crypto::keep_password(typed, cost, chance);              // at the sign-up
//   ...
//   const auto answer = crypto::check_password({.typed = typed, .kept = user.password}, cost);
//   if (!answer) return "wrong name or password";
//   if (answer.outdated()) user.password = crypto::keep_password(typed, cost, chance);
//
// What is kept is a line of text, from which nobody reads the password: whoever takes the file
// has to try words, and pays `cost` for each. It has the form of the PHC, which other libraries
// for Argon2id read and write as well, with its cost and its salt in it:
//
//   $argon2id$v=19$m=19456,t=2,p=1$c29tZXNhbHRzb21lc2FsdA$mM3QmR...
//
// For a name that nobody has, give an empty `kept`: the answer is no, after the same work. If the
// program said no at once, whoever asks would learn from the time which names there are. For the
// same reason a wrong password for a line of an older and lower cost is paid up to `cost`. The
// work is the same, the time only nearly: small memory is a little faster than the same work in
// large. A line that was kept at a higher cost than `cost` takes longer, and a damaged one is
// refused at once.
//
// These calls take as long as their cost says, and nothing else runs on their thread meanwhile. A
// server takes passwords::keeper (vtr/passwords/keeper.hpp), which does the same in small steps
// between its other work. Neither limits how often somebody may guess.
//
// `typed` is bytes, and never cut: a letter with an accent may be written in two ways, which are
// two passwords. The program's own copy of it is the program's to wipe (crypto::wipe).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/input.hpp>
#include <vtr/crypto/key.hpp>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::crypto {

// The line to keep. It becomes a std::string by assignment, and is no secret of the user's, but
// nobody else's business either: whoever has it can try words.
class kept_password {
public:
  // No line is longer. A column of a database that is shorter cuts it, and nobody gets in: most
  // cuts are told as `not_a_kept_password`, but a line without its last 11 characters, or now and
  // then 21, looks like one with a shorter result, and every password is wrong for it.
  static constexpr std::size_t most_size = 118;
  [[nodiscard]] std::string_view view() const noexcept { return {text_.data(), size_}; }
  operator std::string_view() const noexcept { return view(); }

private:
  friend class password_making;
  void add(std::string_view more) noexcept;
  void add(std::uint32_t number) noexcept;
  void add_base64(std::span<const std::byte> bytes) noexcept;

  std::array<char, most_size> text_{};
  std::size_t size_ = 0;
};

// What somebody typed, and the line that was kept for that name, empty when there is none:
// `{.typed = ..., .kept = ...}`. Both are text, so they are named where they are given. It is
// written in the call, as it looks at the caller's bytes.
struct login {
  detail::by_name_only names_please{};
  detail::needed_input typed;
  detail::needed_input kept;
};

// Whether the password was right.
class [[nodiscard]] password_answer {
public:
  constexpr password_answer(bool right, bool outdated) noexcept
      : right_(right), outdated_(right && outdated) {}
  constexpr explicit operator bool() const noexcept { return right_; }
  // It is right, and was kept at a lower cost than today's: keep it again, now that it is known.
  [[nodiscard]] constexpr bool outdated() const noexcept { return outdated_; }
  // Does not compile where it is used, and says why. Of a std::optional it asks whether there is an
  // answer, which there is for a wrong password too, and exec::when_any and exec::first_answer ask
  // the same of a result that they race: whoever read a yes in it would let everybody in. That it
  // is declared is for io::within, which looks for a result that can say no.
  template <class Asked = void>
  [[nodiscard]] bool has_value() const {
    static_assert(sizeof(Asked*) == 0,
                  "a check of a password is not raced, and has no has_value(): an answer is there "
                  "for a wrong password too. Ask `if (answer)`. To end a check early, give it a "
                  "cancel_token, and ask that to stop.");
    return false;
  }
  // Nor does `std::optional<password_answer> a = check(...)`, or the same with std::expected: `if
  // (a)` would then ask whether there is an answer. Such a box made by another spelling, as
  // `std::optional<password_answer> a(check(...))`, does compile: ask what is in it, `if (*a)`.
  template <class Self, class T>
  operator std::optional<T>(this Self&&) = delete;
  template <class Self, class T, class E>
  operator std::expected<T, E>(this Self&&) = delete;

private:
  bool right_;
  bool outdated_;
};

namespace detail {
// The same cost, which a check takes when it reads it from a line, too. Throws: `invalid_argument`
// (`error::cost_too_high`) for more than passphrase_box::most_allowed().
const accepted_cost& cost_for_lines(const accepted_cost& asked);
} // namespace detail

// The two below are the work of the two calls without its slow part, for who does that in steps,
// as passwords::keeper does:
//
//   do {
//     argon2id_run run(work.start(), memory);   // of work.blocks() at least
//     while (!run.fill(n)) { ... }
//     more = work.take(run);
//   } while (more);
//
// They read the texts when they are made, and hold only what 64 bytes say of them, wiped at the
// end. Copies are the same work.

// A new password on its way to the line that is kept.
class password_making {
public:
  // Throws: as keep_password, but for the memory.
  template <random::entropy_source E>
  password_making(input typed, const detail::accepted_cost& cost, E& chance)
      : password_making(typed, cost, salt_from(chance)) {}

  [[nodiscard]] const argon2id_start& start() const noexcept { return start_; }
  [[nodiscard]] std::uint64_t blocks() const noexcept { return start_.cost().blocks(); }
  // Of a run that is filled; whether another has to follow.
  bool take(argon2id_run& run) noexcept;
  // Once `take` said no.
  [[nodiscard]] const kept_password& result() const noexcept { return line_; }

private:
  using salt = std::array<std::byte, 16>;
  password_making(input typed, const detail::accepted_cost& cost, const salt& drawn);
  static void refuse_empty(input typed);
  template <random::entropy_source E>
  static salt salt_from(E& chance) {
    salt out;
    detail::fill_or_raise(chance, out);
    return out;
  }

  salt salt_;
  argon2id_start start_;
  kept_password line_;
};

// A password that somebody typed on its way to the answer.
class password_checking {
public:
  // Throws: as check_password, but for the memory.
  password_checking(login&& what, const detail::accepted_cost& today);

  [[nodiscard]] const argon2id_start& start() const noexcept { return start_; }
  // Of the largest run that may come.
  [[nodiscard]] std::uint64_t blocks() const noexcept {
    return std::max(start_.cost().blocks(), rest_.blocks());
  }
  // Of a run that is filled; whether another has to follow.
  bool take(argon2id_run& run) noexcept;
  // Once `take` said no.
  [[nodiscard]] password_answer result() const noexcept { return {right_, outdated_}; }

private:
  // The parts of a line, and whether there was one.
  struct parts {
    argon2_cost cost;
    std::array<std::byte, 64> salt, hash;
    std::size_t salt_size, hash_size;
    bool there;
  };
  static parts read(std::string_view kept, const argon2_cost& today);
  password_checking(input typed, const parts& kept, const argon2_cost& today);

  argon2id_start start_;
  argon2_cost rest_; // what a wrong password still has to pay; not valid() when nothing
  std::array<std::byte, 64> hash_;
  std::size_t hash_size_;
  bool there_;
  bool outdated_;
  bool right_ = false;
  bool paying_ = false; // the run is that of `rest_`
};

namespace detail {
// All of a password_making or password_checking at once. Throws `out_of_space` without the memory.
template <class Work>
auto work_through(Work work, std::span<argon2_block> memory) {
  if (memory.size() < work.blocks())
    raise<out_of_space>(errc::no_space);
  for (bool more = true; more;) {
    argon2id_run run(work.start(), memory);
    while (!run.fill(~std::uint32_t{0})) {
    }
    more = work.take(run);
  }
  return work.result();
}
} // namespace detail

// The line to keep for a new password. `cost` is an argon2_cost, or a weak_cost for one that is not
// enough(). Throws: `invalid_argument` for no password (`error::empty_passphrase`), for too low a
// cost (`error::cost_too_low`), for one above passphrase_box::most_allowed(), whose lines no check
// takes (`error::cost_too_high`), and for one that is not valid(); `io_failure`
// (`error::entropy_failure`) when `chance` cannot deliver; `out_of_space` when `memory` has fewer
// than cost.blocks(). The memory holds nothing else, and zeros afterwards.
template <random::entropy_source E>
[[nodiscard]] kept_password keep_password(input typed, const detail::accepted_cost& cost, E& chance,
                                          std::span<argon2_block> memory) {
  return detail::work_through(password_making(typed, cost, chance), memory);
}
// Whether `typed` is the password for which `kept` was made, by keep_password or by another
// program in the same form. `today` is what the program keeps new ones at. Throws, before any
// work: `malformed_data` for a line that is neither empty nor of that form
// (`error::not_a_kept_password`): a password as it was typed is never compared; and for one that
// asks for more than passphrase_box::most_allowed() (`error::kept_too_costly`); `invalid_argument`
// for a cost as above; `out_of_space` when `memory` has fewer blocks than the larger of the two
// costs.
inline password_answer check_password(login&& what, const detail::accepted_cost& today,
                                      std::span<argon2_block> memory) {
  return detail::work_through(password_checking(static_cast<login&&>(what), today), memory);
}

#if __STDC_HOSTED__
// The same with memory from the heap, which they give back before they return. Throw also:
// std::bad_alloc, and no `out_of_space`.
template <random::entropy_source E>
[[nodiscard]] kept_password keep_password(input typed, const detail::accepted_cost& cost,
                                          E& chance) {
  password_making work(typed, cost, chance);
  auto memory = detail::argon2_memory(cost.cost);
  return detail::work_through(work, memory);
}
inline password_answer check_password(login&& what, const detail::accepted_cost& today) {
  const password_checking work(static_cast<login&&>(what), today);
  std::vector<argon2_block> memory(static_cast<std::size_t>(work.blocks()));
  return detail::work_through(work, memory);
}
#endif

} // namespace vtr::crypto
