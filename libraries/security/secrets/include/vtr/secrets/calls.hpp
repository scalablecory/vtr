// A secret in a file, and a passphrase from a person: the calls of a program that has something to
// hide and no network. A program includes <vtr/secrets/system.hpp> and links vtr::secrets-system,
// where these functions are for the system that it is built for.
//
//   // Made once, and read back in each run after that.
//   const auto key = secrets::read_or_make_key<crypto::box::key>("backup.key", chance);
//
// What is promised of a file that this makes:
//   - It is for the program's user alone from the moment that it is there, or it is not made
//     (error::no_rights_here): a stick with FAT gives everybody every right. That is looked at
//     before the secret is drawn.
//   - Under its name it is whole or not there, also after a power cut or on a full disk, and what
//     a call returned is still there afterwards. A cut can leave a file `NAME.0123456789abcdef.new`
//     behind, which nobody reads.
//   - Nothing takes the place of a file that was there, but by `replace`. Of two programs that
//     start at one moment one makes the secret, and the other reads that one.
//
// What is promised of a file that is read: a secret that others on the computer can read or change
// is refused (error::others_can_use) by the calls that end with a key or make one. `read` says it
// instead. The administrator is no other: nothing is hidden from that person. Where the system
// does not say who can, the calls go on without a word; `read` answers known::not_known.
//
// Not defended: whoever may write in the folder can take the file away or put an older one there;
// and memory that the system writes to its swap file.
//
// A path is UTF-8 on every system. All calls block. They may run in several threads at once.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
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
  known others_can_write; // and so put a secret of theirs there
};
// The same with the bytes.
struct kept {
  bytes content;
  known others_can_read;
  known others_can_write;
};

// Whether a new file has to be for its user alone.
enum class privacy : std::uint8_t {
  required,    // it is, or there is no file
  if_possible, // where the disk knows rights; for what is locked already
};
inline constexpr privacy if_possible = privacy::if_possible;

// More than any key and its certificates; what `read` takes when it is not told otherwise.
inline constexpr std::size_t most_secret = std::size_t{1} << 20;
inline constexpr std::size_t any_size = ~std::size_t{0};

// The file's content, or nothing when no file has the name (or its folder is not there). Throws:
// `io_failure` (`cannot_read`) for a folder, a pipe, and what this user may not open;
// `malformed_data` (`too_long`) for more than `most` bytes; std::bad_alloc.
[[nodiscard]] std::optional<kept> read(std::string_view path, std::size_t most = most_secret);
// The same into `room`, and no more than it holds.
[[nodiscard]] std::optional<found> read(std::string_view path, std::span<std::byte> room);

// Makes the file. Throws, and has made nothing: `state_conflict` (`already_there`);
// `io_failure` (`no_rights_here`, `cannot_write`); `out_of_space` (`disk_full`). Also `io_failure`
// (`perhaps_lost`) with the file made, when the system does not say that it is on the disk.
void make(std::string_view path, std::span<const std::byte> content,
          privacy rights = privacy::required);
// Puts the content in the place of what the file has, or makes it. Whoever reads meanwhile has the
// old content or the new. Throws as `make`, with the old file as it was, but never `already_there`.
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
// The lock for `path`, which need not be there; nothing when another program has it, or this one.
// Where the file system knows no locks, or the folder is not there, it holds nothing. On Linux it
// is one for all files of a folder.
[[nodiscard]] std::optional<file_lock> lock(std::string_view path);

// Asks the person at the terminal for a passphrase, which is not shown as it is typed. Its bytes
// are UTF-8 on every system, as the keyboard gives them: a letter with an accent can be written in
// two ways, which are two passphrases. When the program is not at a terminal, it is the next line
// of the standard input, and `prompt` is not shown. It is never cut: what is no single line of text
// of up to 1024 bytes is not taken. Ctrl-C ends the program as always, with the terminal as before.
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
bytes read_or_make(std::string_view path, drawer draw);
[[nodiscard]] bytes read_closed(std::string_view path);
} // namespace detail

// The file's content, or that of `draw()`, a range of bytes, which is then kept there. `draw` is
// called at most once, and only when a file for this user alone is ready to take it. Of a program
// that starts twice at one moment, both return the same. Throws: as `read` and `make`;
// `state_conflict` (`others_can_use`); `malformed_data` (`empty`); and with nothing made,
// `invalid_argument` (`nothing_to_keep`) when `draw` gives no byte, and what `draw` throws.
template <class Draw>
  requires std::is_convertible_v<const std::invoke_result_t<Draw&>&, std::span<const std::byte>>
[[nodiscard]] bytes read_or_make(std::string_view path, Draw&& draw) {
  // An object also when `draw` is a function, whose address is no void*.
  auto drawn = [&draw] {
    const auto secret = draw();
    return bytes(std::span<const std::byte>(secret));
  };
  return detail::read_or_make(
      path, {&drawn, [](void* object) { return (*static_cast<decltype(drawn)*>(object))(); }});
}

// A private key: made of a source of chance, or of bytes that were kept (crypto::box::key,
// crypto::ed25519::key and the others of its kind).
template <class K, class Chance>
concept private_key = requires(const K key, Chance& chance, std::span<const std::byte> bytes) {
  { K::generate(chance) } -> std::same_as<K>;
  { K::from_bytes(bytes) } -> std::same_as<K>;
  { key.view() } -> std::convertible_to<std::span<const std::byte>>;
};

// The key in the file. The first call makes it, from `chance`, and keeps it. Throws as
// `read_or_make`, and what K throws: for a file that was cut, or never filled in.
template <class K, random::entropy_source Chance>
  requires private_key<K, Chance>
[[nodiscard]] K read_or_make_key(std::string_view path, Chance& chance) {
  return K::from_bytes(read_or_make(path, [&] {
                         const K drawn = K::generate(chance);
                         return bytes(drawn.view());
                       }).view());
}

// The key in the file, and never a new one: for a program that opens what was locked with it.
// Throws as `read`; `state_conflict` (`not_there`, `others_can_use`); and what K throws.
template <class K>
[[nodiscard]] K read_key(std::string_view path) {
  return K::from_bytes(detail::read_closed(path).view());
}

} // namespace vtr::secrets
