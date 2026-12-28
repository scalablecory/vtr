// A secret in a file, and a passphrase from a person: the calls of a program that has something to
// hide and no network. A program includes <vtr/secrets/system.hpp> and links vtr::secrets-system,
// where these functions are for the system that it is built for.
//
//   // Made once, and read back in each run after that.
//   const auto path = secrets::path_for("backup", "backup.key");
//   const auto key = secrets::read_or_make_key<crypto::box::key>(path, chance);
//
// What is promised of a file that this makes:
//   - It is for the program's user alone from the moment that it is there, or it is not made
//     (error::no_rights_here): a stick with FAT gives everybody every right. That is looked at
//     before the secret is drawn.
//   - Under its name it is whole or not there, also after a power cut or on a full disk, and what
//     a call returned is still there afterwards. The end of the program in the middle can leave a
//     file `NAME.0123456789abcdef.new` behind with the secret in it, for this user alone. Nobody
//     reads it, and the next `read_or_make`, `make` or `replace` of NAME that comes a minute later
//     removes it.
//   - Nothing takes the place of a file that was there, but by `replace`. Of two programs that
//     start at one moment one makes the secret, and the other reads that one.
//
// What is promised of a file that is read: a secret that others on the computer can read, change or
// exchange is refused by the calls that end with a key or make one (error::others_can_use and the
// three behind it). `read` says it instead. Others can exchange it when they may write in its
// folder, unless only the owner of a file may take it away there, as in /tmp. The folders above
// that one are not looked at. The administrator is no other: nothing is hidden from that person.
// Where the system does not say who can, the calls go on without a word; `read` answers
// known::not_known.
//
// On Linux a program that runs as the administrator (sudo) may keep its secret in the folder of
// another user, but follows no link there, nor one that others may have put in a folder like /tmp:
// they would choose which file is read or written.
//
// Not defended:
//   - Whoever may write in a folder above can put another folder in its place.
//   - Whoever may write in one like /tmp before the first start can choose the secret, by a link to
//     a file of this user's whose content they know.
//   - The user in whose folder the administrator's program keeps its secret can take the file away,
//     and put there again what the administrator had in that folder before.
//   - Memory that the system writes to its swap file, or to a file when the program crashes.
//   - On Windows, a power cut just after another program made the secret that this one found:
//     Windows promises that only to who makes it.
//
// A path is UTF-8 on every system. All calls block. They may run in several threads at once.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/secrets/bytes.hpp>
#include <vtr/secrets/error.hpp>

namespace vtr::secrets {

// Whether something is so; a system does not always say.
enum class known : std::uint8_t { no, yes, not_known };

// What `read` into a buffer found. As many bytes as there was room for mean that there may be more.
struct found {
  std::size_t size;
  known others_can_read;
  known others_can_write; // the file, or another one in its place, with a secret of theirs
  // What to tell a person when either is yes. `folder_is_open`: the file itself is closed.
  error because = error::others_can_use;
};
// The same with the bytes.
struct kept {
  bytes content;
  known others_can_read;
  known others_can_write;
  error because = error::others_can_use;
};

// Whether a new file has to be for its user alone.
enum class privacy : std::uint8_t {
  required,    // it is, or there is no file
  with_group,  // the group of its folder may use it too
  if_possible, // where the disk knows rights; for what is locked already
};
inline constexpr privacy if_possible = privacy::if_possible;

// Says that the group of the file, and of its folder, is meant to have it: for the volume of a
// container, which belongs to the administrator and a group of its own (Kubernetes' fsGroup,
// OpenShift's group 0), and whose files may get the group's rights again at each start. Everybody
// in that group can then read the secret, change it and exchange it. All others are refused as
// before. A new file is for its user alone all the same. On Windows it changes nothing.
struct with_group_t {
  constexpr operator privacy() const noexcept { return privacy::with_group; }
};
inline constexpr with_group_t with_group;

// More than any key and its certificates; what `read` takes when it is not told otherwise.
inline constexpr std::size_t most_secret = std::size_t{1} << 20;
inline constexpr std::size_t any_size = ~std::size_t{0};

// The whole path of `file`, in the folder where the programs of this user keep their things. So a
// program finds its secret again from whatever folder it is started: "garage.code" alone would be
// another file, and another secret, in each. On Linux it is ~/.local/share/PROGRAM/FILE (or what
// XDG_DATA_HOME says), on Windows %LOCALAPPDATA%\PROGRAM\FILE. The folder is made if it is not
// there, for this user alone.
//
// Another user, or another environment, is another place, and so another secret: with sudo it is
// most often the administrator's home, and cron does not know an XDG_DATA_HOME that is set for the
// desktop. A service on Linux often has no such place (`no_place`), and one on Windows gets a place
// that nobody looks in, that of the account that it runs as. Such a program is given its path.
//
// Throws: `invalid_argument` for a name that is empty or has a slash in it; `io_failure`
// (`no_place`, `cannot_write`); `out_of_space` (`disk_full`).
[[nodiscard]] std::string path_for(std::string_view program, std::string_view file);

// The file's content, or nothing when no file has the name (or its folder is not there). Throws:
// `io_failure` (`cannot_read`) for a folder, a pipe, what this user may not open, and a link that
// the system cannot follow, as Windows cannot one that Linux made on its disk;
// `invalid_argument` (`name_too_long`); `malformed_data` (`too_long`) for more than `most` bytes;
// std::bad_alloc.
[[nodiscard]] std::optional<kept> read(std::string_view path, std::size_t most = most_secret);
// The same into `room`, and no more than it holds.
[[nodiscard]] std::optional<found> read(std::string_view path, std::span<std::byte> room);

// Makes the file. Throws, and has made nothing: `state_conflict` (`already_there`,
// `folder_is_open`); `io_failure` (`no_rights_here`, `cannot_write`); `invalid_argument`
// (`name_too_long`); `out_of_space` (`disk_full`). Also `io_failure` (`perhaps_lost`) with the file
// made, when the system does not say that it is on the disk.
void make(std::string_view path, std::span<const std::byte> content,
          privacy rights = privacy::required);
// Puts the content in the place of what the file has, or makes it. When `path` is a link, that is
// the file that it leads to, and the link stays. Whoever reads meanwhile has the old content or the
// new. Throws as `make`, with the old file as it was, but never `already_there`.
void replace(std::string_view path, std::span<const std::byte> content,
             privacy rights = privacy::required);

// Keeps other programs that ask for the same lock out while it lives, so that of two that read,
// change and replace a file neither loses the other's change. It keeps nobody else out.
class file_lock {
public:
  file_lock(file_lock&& other) noexcept : what_(other.what_) { other.what_ = none; }
  file_lock& operator=(file_lock&&) = delete;
  ~file_lock();

  // For lock() only: what the system calls the lock, or `none`.
  static constexpr std::intptr_t none = -1;
  explicit file_lock(std::intptr_t what) noexcept : what_(what) {}

private:
  std::intptr_t what_;
};
// The lock for `path`, which need not be there; nothing means that another program has it, or this
// one, and never anything else. It is one for all files of a folder. On Windows it needs a file of
// its own, `.vtr-secrets-lock`, which stays in the folder, hidden and empty. Throws: `io_failure`
// (`cannot_lock`) when there can be none.
[[nodiscard]] std::optional<file_lock> lock(std::string_view path);

// Asks the person at the terminal for a passphrase, which is not shown as it is typed. Its bytes
// are UTF-8 on every system, as the keyboard gives them: a letter with an accent can be written in
// two ways, which are two passphrases. When the program is not at a terminal, it is the next line
// of the standard input, and `prompt` is not shown. It is never cut: what is no single line of text
// of up to 1024 bytes is not taken. Ctrl-C ends the program as always, with the terminal as before.
// One question at a time: a second thread that asks waits for the answer to the first.
// Throws: `io_failure` (`no_answer`; `would_show` when the terminal cannot stop showing it) and
// `invalid_argument` (`answer_too_long`, `not_text`, `several_lines`).
[[nodiscard]] bytes ask_passphrase(std::string_view prompt);
// The same for a new one, which a person types twice, as nobody sees a slip. After three tries that
// differ or are empty: `invalid_argument` (`not_the_same`). Not at a terminal, it is one line.
[[nodiscard]] bytes ask_new_passphrase(std::string_view prompt);

namespace detail {
// A function that gives a secret, by reference.
struct drawer {
  void* function;
  bytes (*call)(void*);
};
// The secret, and whether this call made it.
struct answer {
  bytes content;
  bool made;
};
// `rights` is not if_possible: a secret in the clear is never for everybody.
[[nodiscard]] answer read_or_make(std::string_view path, drawer draw, privacy rights);
[[nodiscard]] bytes read_closed(std::string_view path, privacy rights = privacy::required);
// For who does not ask whether the secret was made just now.
struct say_nothing {
  constexpr void operator()() const noexcept {}
};

template <class Draw, class Made>
bytes read_or_make_with(std::string_view path, Draw& draw, Made& when_made, privacy rights) {
  // An object also when `draw` is a function, whose address is no void*.
  auto drawn = [&draw] {
    const auto secret = draw();
    return bytes(std::span<const std::byte>(secret));
  };
  answer got = read_or_make(
      path, {&drawn, [](void* object) { return (*static_cast<decltype(drawn)*>(object))(); }},
      rights);
  if (got.made)
    when_made();
  return std::move(got.content);
}

template <class Draw>
concept draws_secret =
    std::is_convertible_v<const std::invoke_result_t<Draw&>&, std::span<const std::byte>>;
} // namespace detail

// The file's content, or that of `draw()`, a range of bytes, which is then kept there. `draw` is
// called at most once, and only when a file for this user alone can be made here. Of a program
// that starts twice at one moment, both return the same.
//
// `when_made()` is called when this call made the file, and it is on the disk. It is the place to
// say so, with the path: a person who did not expect a new secret sees that the old one is
// somewhere else, before anything is locked with the new. It is not called when that ends with
// `perhaps_lost`, nor when the program is ended just before: the next start then finds the file and
// says nothing. What must not be missed is said at each start, or kept beside the secret.
//
// Throws: as `read` and `make`; `state_conflict` (`others_can_use`, `given_to_others`,
// `somebody_elses`, `folder_is_open`); `malformed_data` (`empty`); and with nothing made,
// `invalid_argument` (`nothing_to_keep`) when `draw` gives no byte, and what `draw` throws. What
// `when_made` throws passes through too, and the file stays.
template <detail::draws_secret Draw, std::invocable Made = detail::say_nothing>
[[nodiscard]] bytes read_or_make(std::string_view path, Draw&& draw, Made&& when_made = {}) {
  return detail::read_or_make_with(path, draw, when_made, privacy::required);
}
template <detail::draws_secret Draw, std::invocable Made = detail::say_nothing>
[[nodiscard]] bytes read_or_make(std::string_view path, Draw&& draw, with_group_t,
                                 Made&& when_made = {}) {
  return detail::read_or_make_with(path, draw, when_made, privacy::with_group);
}

// A private key: made of a source of chance, or of bytes that were kept (crypto::box::key,
// crypto::ed25519::key and the others of its kind).
template <class K, class Chance>
concept private_key = requires(const K key, Chance& chance, std::span<const std::byte> bytes) {
  { K::generate(chance) } -> std::same_as<K>;
  { K::from_bytes(bytes) } -> std::same_as<K>;
  { key.view() } -> std::convertible_to<std::span<const std::byte>>;
};

// The key in the file. The first call makes it, from `chance`, keeps it, and calls `when_made()`.
// Throws as `read_or_make`, and what K throws: for a file that was cut, or never filled in.
template <class K, random::entropy_source Chance, std::invocable Made = detail::say_nothing>
  requires private_key<K, Chance>
[[nodiscard]] K read_or_make_key(std::string_view path, Chance& chance, Made&& when_made = {}) {
  const auto draw = [&] {
    const K drawn = K::generate(chance);
    return bytes(drawn.view());
  };
  return K::from_bytes(read_or_make(path, draw, when_made).view());
}
template <class K, random::entropy_source Chance, std::invocable Made = detail::say_nothing>
  requires private_key<K, Chance>
[[nodiscard]] K read_or_make_key(std::string_view path, Chance& chance, with_group_t,
                                 Made&& when_made = {}) {
  const auto draw = [&] {
    const K drawn = K::generate(chance);
    return bytes(drawn.view());
  };
  return K::from_bytes(read_or_make(path, draw, with_group, when_made).view());
}

// The key in the file, and never a new one: for a program that opens what was locked with it.
// Throws as `read_or_make`; `state_conflict` (`not_there`); and what K throws.
template <class K>
[[nodiscard]] K read_key(std::string_view path) {
  return K::from_bytes(detail::read_closed(path).view());
}
template <class K>
[[nodiscard]] K read_key(std::string_view path, with_group_t) {
  return K::from_bytes(detail::read_closed(path, privacy::with_group).view());
}

} // namespace vtr::secrets
