// A file locked with a passphrase (decision 0279): the words alone open it, on any computer.
//
//   using crypto::passphrase_box;
//   const auto mine = passphrase_box::make(words, crypto::argon2_cost::half_a_second(), chance);
//   file = mine.lock({.name = "notes", .content = text});
//   ...
//   const auto opened = passphrase_box::open(words, "notes", file, chance);
//   if (!opened) std::println("{}", describe(opened.error().why));
//   else file = opened->box.lock({.name = "notes", .content = changed}); // without a second wait
//
// `make` and `open` are slow and take memory on purpose, as much as their cost says (argon2.hpp):
// whoever tries words has to pay the same for each. `lock` is as fast as crypto::box, and all that
// box.hpp says of a name, an old file and the length holds here too.
//
// The file, numbers in little-endian order, is 96 bytes longer than its content:
//
//   "vtrlock1"                                       8
//   Argon2id's memory in KiB, its passes, its lanes  4 each
//   the salt                                         16
//   the check                                        32
//   a crypto::box of the content under the name      12 + content + 16
//
// Argon2id makes 64 bytes of the words, the salt and the cost: the box's key and the check. `open`
// compares the check before it looks at the box. So it can tell wrong words from damaged content,
// and a file opens under one passphrase only: without the check, somebody could make one that shows
// two people two contents. A changed salt or cost gives another check. Whoever tries words learns
// from the check what the box's tag tells as well.
//
// A file may come from a stranger, and says itself what it costs to open. `open` looks at that
// first, and takes neither memory nor time for more than `most`: if the caller names no other,
// passphrase_box::most_allowed(), so a stranger's file can make a program take 1 GiB for a few
// seconds. One that asks for very little harms nothing: it opens only for who knows its words, and
// then a person who knew them made it.
//
// The words are bytes. A line that was read with its end in it is another passphrase than the one
// without. The same words typed on two systems open the file if both give them as UTF-8; a letter
// that can be written in two ways, such as an e with an accent, may still be two different things
// on two keyboards. Nothing brings back a forgotten passphrase.
//
// Not for the passwords of a server's users: there is nothing here that keeps and checks them.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#if __STDC_HOSTED__
#include <limits>
#include <new>
#include <utility>
#include <vector>
#endif
#include <vtr/core/failure.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/input.hpp>
#include <vtr/crypto/key.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::crypto {

// Why a file did not open.
enum class passphrase_refusal : std::uint8_t {
  not_locked_so,    // its first 8 bytes are not those of such a file
  cut_short,        // it is shorter than one with no content; nobody looked at the words
  too_costly,       // it asks for more memory or time than the caller allows
  wrong_passphrase, // other words; or its first 68 bytes were changed, which looks the same
  damaged,          // the words are right, and the rest was changed or cut, or has another name
};

// What happened, for whoever runs the program: a static text.
[[nodiscard]] constexpr const char* describe(passphrase_refusal why) noexcept {
  switch (why) {
  case passphrase_refusal::not_locked_so:
    return "this file was not locked with a passphrase by this program, or its beginning is "
           "damaged";
  case passphrase_refusal::cut_short:
    return "the file is cut short: it ends before its content begins";
  case passphrase_refusal::too_costly:
    return "to open this file takes more memory or time than is allowed here: it may be a "
           "stranger's or damaged, or your own from a program that allowed more";
  case passphrase_refusal::wrong_passphrase:
    return "the passphrase is wrong, or the beginning of the file is damaged";
  case passphrase_refusal::damaged:
    return "the passphrase is right, but the file is damaged, or was locked under another name";
  }
  return "unknown refusal";
}

// A refusal, and what the file asks for: a program that knows the file for its own can say it and
// allow that much. `asked` is all zeros when the file did not say.
struct passphrase_not_opened {
  passphrase_refusal why;
  argon2_cost asked{0, 0, 0};
};

// A cost that `make` takes although it is not enough(): for a test, or a machine that has no more
// memory. With it, words that a person can remember are soon found.
struct weak_cost {
  argon2_cost cost;
};

template <class Content>
struct passphrase_opened;

namespace detail {
// The cost that `make` is given: one that is enough(), or a weak_cost. Its type is written in the
// call: these are templates, which take no braces alone, as one pair more could mean a weak_cost.
struct accepted_cost {
  argon2_cost cost;
  // Throws: `invalid_argument` (`error::cost_too_low`, or for a cost that is not valid()).
  template <std::same_as<argon2_cost> C>
  accepted_cost(const C& asked) : cost(asked) {
    if (!asked.valid())
      raise<invalid_argument>(errc::invalid_argument);
    if (!asked.enough())
      raise<invalid_argument>(error::cost_too_low);
  }
  template <std::same_as<weak_cost> C>
  accepted_cost(const C& asked) : cost(asked.cost) {
    if (!cost.valid())
      raise<invalid_argument>(errc::invalid_argument);
  }
};

// What the words, a salt and a cost give.
struct passphrase_keys {
  static constexpr std::size_t check_size = 32;
  box::key key;
  std::array<std::byte, check_size> check;
};

// What the file says before its box. The key and the check depend on the cost and the salt.
struct passphrase_header {
  static constexpr std::size_t salt_size = 16;
  static constexpr std::size_t size = 8 + 3 * 4 + salt_size + passphrase_keys::check_size;

  argon2_cost cost;
  std::array<std::byte, salt_size> salt;
  std::array<std::byte, passphrase_keys::check_size> check;

  void write(std::span<std::byte, size> out) const noexcept;
  // The header of `file` when it is worth deriving a key for it, and why not otherwise.
  static std::expected<passphrase_header, passphrase_not_opened>
  read(std::span<const std::byte> file, std::uint64_t most_blocks,
       std::uint64_t most_work_kib) noexcept;
  // `memory` has at least cost.blocks().
  [[nodiscard]] passphrase_keys keys(input words, std::span<argon2_block> memory) const;
};

#if __STDC_HOSTED__
// Memory for one key. Throws: std::bad_alloc, also for more than this machine can address.
[[nodiscard]] inline std::vector<argon2_block> argon2_memory(const argon2_cost& cost) {
  if (cost.blocks() > std::numeric_limits<std::ptrdiff_t>::max() / sizeof(argon2_block))
    throw std::bad_alloc();
  return std::vector<argon2_block>(static_cast<std::size_t>(cost.blocks()));
}
#endif
} // namespace detail

// A passphrase whose slow work is done: it locks files, which the words open. One box is good for
// 2^32 of them in all, those counted that a box from `open` locks: it has the same key. Copies are
// the same. It holds the key, and wipes it when it dies.
class passphrase_box {
public:
  // How much longer a file is than its content.
  static constexpr std::size_t overhead = detail::passphrase_header::size + box::overhead;
  // What `open` allows a file when it is not told otherwise: argon2_cost::few_seconds(), in up to
  // 64 lanes, which are 2 MiB more to go through beside its 4 GiB.
  static constexpr argon2_cost most_allowed() noexcept {
    argon2_cost most = argon2_cost::few_seconds();
    most.lanes = 64;
    return most;
  }

#if __STDC_HOSTED__
  // From new words, with a salt from `chance`, which must outlive the box. `cost` is an
  // argon2_cost, or a weak_cost for one that is not enough(). Takes `cost.bytes()` from the heap,
  // and gives them back, wiped, before it returns. A cost over what `open` allows is accepted: then
  // `open` needs a `most` too. Throws: `invalid_argument` for no words (`error::empty_passphrase`),
  // for too low a cost (`error::cost_too_low`) and for one that is not valid(); `io_failure`
  // (`error::entropy_failure`) when `chance` cannot deliver; std::bad_alloc without the memory: the
  // cost is never made smaller. A system that promises more memory than it has, as Linux does, may
  // end the program instead.
  template <random::entropy_source E>
  [[nodiscard]] static passphrase_box make(input words, const detail::accepted_cost& cost,
                                           E& chance) {
    refuse_empty(words);
    auto memory = detail::argon2_memory(cost.cost);
    return make(words, cost, chance, memory);
  }
  // The content of `file`, and a box that locks again with the same words, salt and cost. `chance`
  // is for that box, which it must outlive. Takes the memory that the file asks for if it is
  // within `most`, by memory and by work_kib(). Throws: std::bad_alloc, and `invalid_argument`
  // for a `most` that is not valid().
  template <random::entropy_source E>
  [[nodiscard]] static std::expected<passphrase_opened<std::vector<std::byte>>,
                                     passphrase_not_opened>
  open(input words, input name, input file, E& chance, const argon2_cost& most = most_allowed());

  // The file for this content and name. Throws as box::lock.
  [[nodiscard]] std::vector<std::byte> lock(to_lock&& what) const {
    if (what.content.size() > box::cipher::max_message)
      raise<invalid_argument>(errc::invalid_argument);
    std::vector<std::byte> out(what.content.size() + overhead);
    (void)lock(out, static_cast<to_lock&&>(what));
    return out;
  }
#endif

  // The same in the caller's memory, which holds nothing else and is all zeros in its used part
  // afterwards. Throws `out_of_space` when it has fewer than cost.blocks(), and as above.
  template <random::entropy_source E>
  [[nodiscard]] static passphrase_box make(input words, const detail::accepted_cost& cost,
                                           E& chance, std::span<argon2_block> memory) {
    refuse_empty(words);
    if (memory.size() < cost.cost.blocks())
      raise<out_of_space>(errc::no_space);
    detail::passphrase_header header{.cost = cost.cost, .salt = {}, .check = {}};
    detail::fill_or_raise(chance, header.salt);
    const detail::passphrase_keys keys = header.keys(words, memory);
    header.check = keys.check;
    return passphrase_box(header, keys.key, chance);
  }
  // The same with the content in `room`, at its beginning; the file may lie in `room`, anywhere.
  // Here `memory` is the bound on the memory: a file that asks for more is too_costly, and
  // `asked.blocks()` says how much it needs. The work has a bound of its own: a file with little
  // memory and many passes takes as long as one at few_seconds(), 4 GiB gone through. That is a
  // minute and more on a small machine, which names what it made its files with, as
  // `argon2_cost::small_machine().work_kib()`. Throws, before any work and with `room` unchanged:
  // `out_of_space` when it is too small, `invalid_argument` when the name lies in it.
  template <random::entropy_source E>
  [[nodiscard]] static std::expected<passphrase_opened<std::span<std::byte>>, passphrase_not_opened>
  open(std::span<std::byte> room, input words, input name, input file, E& chance,
       std::span<argon2_block> memory, std::uint64_t most_work_kib = most_allowed().work_kib());

  // The file into `room`; returns the filled part, at its beginning. The content may lie in `room`,
  // anywhere. Throws as box::lock in a buffer, with `room` unchanged.
  [[nodiscard]] std::span<std::byte> lock(std::span<std::byte> room, to_lock&& what) const;

  // What it took to make this. A program on a faster machine can make a new box at a higher cost,
  // and lock the content again with that.
  [[nodiscard]] const argon2_cost& cost() const noexcept { return header_.cost; }

private:
  template <random::entropy_source E>
  passphrase_box(const detail::passphrase_header& header, const box::key& key, E& chance) noexcept
      : header_(header), box_(key, chance) {}

  static void refuse_empty(input words) {
    if (words.size() == 0)
      raise<invalid_argument>(error::empty_passphrase);
  }
  // Whether the words that gave `found` are those that the file was locked with. It is public then.
  static bool are_right(const detail::passphrase_keys& found,
                        const detail::passphrase_header& header) noexcept;
  // Throws what `open` in a `room` throws before its work.
  static void check_room(std::span<const std::byte> room, input name, input file);

  detail::passphrase_header header_;
  box box_;
};

// An opened file. Nothing erases the content; crypto::wipe does.
template <class Content>
struct passphrase_opened {
  Content content;
  passphrase_box box;
};

template <random::entropy_source E>
std::expected<passphrase_opened<std::span<std::byte>>, passphrase_not_opened>
passphrase_box::open(std::span<std::byte> room, input words, input name, input file, E& chance,
                     std::span<argon2_block> memory, std::uint64_t most_work_kib) {
  const auto header = detail::passphrase_header::read(file.view(), memory.size(), most_work_kib);
  if (!header)
    return std::unexpected(header.error());
  check_room(room, name, file);
  const detail::passphrase_keys keys = header->keys(words, memory);
  if (!are_right(keys, *header))
    return std::unexpected(
        passphrase_not_opened{passphrase_refusal::wrong_passphrase, header->cost});
  const passphrase_box mine(*header, keys.key, chance);
  const auto content =
      mine.box_.open(room, name, file.view().subspan(detail::passphrase_header::size));
  if (!content)
    return std::unexpected(passphrase_not_opened{passphrase_refusal::damaged, header->cost});
  return passphrase_opened<std::span<std::byte>>{*content, mine};
}

#if __STDC_HOSTED__
template <random::entropy_source E>
std::expected<passphrase_opened<std::vector<std::byte>>, passphrase_not_opened>
passphrase_box::open(input words, input name, input file, E& chance, const argon2_cost& most) {
  if (!most.valid())
    raise<invalid_argument>(errc::invalid_argument);
  const auto header = detail::passphrase_header::read(file.view(), most.blocks(), most.work_kib());
  if (!header)
    return std::unexpected(header.error());
  std::vector<std::byte> content(file.size() - overhead);
  auto memory = detail::argon2_memory(header->cost);
  auto opened = open(content, words, name, file, chance, memory, most.work_kib());
  if (!opened)
    return std::unexpected(opened.error());
  return passphrase_opened<std::vector<std::byte>>{std::move(content), opened->box};
}
#endif

} // namespace vtr::crypto
