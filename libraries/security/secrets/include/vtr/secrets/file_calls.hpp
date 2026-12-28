// For whoever brings secrets to a system: what calls.hpp promises of files, over the few calls
// that a system has to give (`file_calls`). secrets-linux and secrets-windows are made of it, and
// the tests, whose files fail at each step.
//
// What is there under the name, and what a program gets:
//
//   nothing                             the secret is made
//   a whole file of this user's         it is read
//   an empty one                        error::empty, and it stays
//   cut, or zeros                       it is read; a key type refuses it (from_bytes)
//   others can read or change it, or    error::others_can_use; the administrator is no other
//     it is another user's
//   the system does not say who can     it is read
//   a folder, a pipe, no right          error::cannot_read
//   a link to a file                    that file
//   a link to nothing                   error::cannot_read, as nothing can be made there
//   another program makes it just now   that program's
//
// And while it is made:
//
//   a disk without rights               error::no_rights_here, before the secret is drawn
//   no room, at any step                error::disk_full, and the new file is taken away
//   no right to make a file             error::cannot_write
//   the end of the program at any step  the name is there with all of it, or not at all
//   a cut after the name is given       it stays: the folder is written before this returns, or
//                                       error::perhaps_lost
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/bytes.hpp>
#include <vtr/secrets/calls.hpp>
#include <vtr/secrets/error.hpp>

namespace vtr::secrets {

// How a call of the system ended.
enum class outcome : std::uint8_t {
  done,
  nothing, // no file has the name
  exists,  // a file has the name
  full,    // no room on the disk
  failed,  // anything else
};

// Who can use an open file, beside its user and the administrator.
struct rights {
  known others_can_read;
  known others_can_write;
};

// The calls of a system. `file` is an open file, which is closed when it goes; `name` is what the
// system calls the new file. None throws but for memory.
template <class C>
concept file_calls =
    std::movable<typename C::file> && std::default_initializable<typename C::name> &&
    requires(C& calls, typename C::file& file, typename C::name& made,
             const typename C::name& its_name, std::string_view path, std::span<std::byte> room,
             std::span<const std::byte> content, bool replace) {
      // For reading: done, nothing (also when the folder is not there) or failed, which it is for
      // all that is no file. A pipe does not hold it up.
      { calls.open(path, file) } -> std::same_as<outcome>;
      { calls.who_can(file) } -> std::same_as<rights>;
      // The next bytes, none at the end; nothing when it failed.
      { calls.read(file, room) } -> std::same_as<std::optional<std::size_t>>;
      // A new file in the folder of `path`, for this user alone if the disk knows rights, under a
      // drawn name that nobody else uses, open for writing.
      { calls.make_beside(path, file, made) } -> std::same_as<outcome>;
      { calls.write(file, content) } -> std::same_as<outcome>; // all of it
      { calls.flush(file) } -> std::same_as<outcome>;          // to the disk itself
      // Gives the closed file the name `path`. In one step: at no moment is there half of it, and
      // without `replace` it ends with `exists` when anything has the name.
      { calls.give_name(its_name, path, replace) } -> std::same_as<outcome>;
      { calls.flush_name(path) } -> std::same_as<outcome>; // the folder, to the disk itself
      { calls.remove(its_name) };
    };

namespace file_steps {

[[noreturn]] inline void refuse_to_write(outcome why) {
  if (why == outcome::full)
    raise<out_of_space>(error::disk_full);
  raise<io_failure>(error::cannot_write);
}

// Opens the file; false when there is none.
template <file_calls C>
bool open(C& calls, std::string_view path, typename C::file& file) {
  const outcome how = calls.open(path, file);
  if (how == outcome::nothing)
    return false;
  if (how != outcome::done)
    raise<io_failure>(error::cannot_read);
  return true;
}

// Fills `room` from the file; returns how much there was.
template <file_calls C>
std::size_t fill(C& calls, typename C::file& file, std::span<std::byte> room) {
  std::size_t size = 0;
  while (size < room.size()) {
    const auto some = calls.read(file, room.subspan(size));
    if (!some)
      raise<io_failure>(error::cannot_read);
    if (*some == 0)
      break;
    size += *some;
  }
  return size;
}

template <file_calls C>
std::optional<found> read(C& calls, std::string_view path, std::span<std::byte> room) {
  typename C::file file;
  if (!open(calls, path, file))
    return std::nullopt;
  const rights who = calls.who_can(file);
  return found{fill(calls, file, room), who.others_can_read, who.others_can_write};
}

template <file_calls C>
std::optional<kept> read(C& calls, std::string_view path, std::size_t most) {
  typename C::file file;
  if (!open(calls, path, file))
    return std::nullopt;
  const rights who = calls.who_can(file);
  // Room that doubles: what a system says of a file's size is not always so.
  bytes room(std::min<std::size_t>(most, 4096));
  std::size_t size = 0;
  for (;;) {
    size += fill(calls, file, std::span<std::byte>(room).subspan(size));
    if (size < room.size())
      break;
    if (room.size() >= most) {
      std::byte one{};
      if (fill(calls, file, {&one, 1}) != 0)
        raise<malformed_data>(error::too_long);
      break;
    }
    room = room.resized(room.size() > most / 2 ? most : 2 * room.size());
  }
  return kept{room.resized(size), who.others_can_read, who.others_can_write};
}

// The content of a file that only this user can use, or nothing.
template <file_calls C>
std::optional<bytes> read_closed(C& calls, std::string_view path) {
  auto there = read(calls, path, most_secret);
  if (!there)
    return std::nullopt;
  if (there->others_can_read == known::yes || there->others_can_write == known::yes)
    raise<state_conflict>(error::others_can_use);
  if (there->content.empty())
    raise<malformed_data>(error::empty);
  return std::move(there->content);
}

// A new file until it has its name; without one it is taken away.
template <file_calls C>
class new_file {
public:
  new_file(C& calls, std::string_view path, privacy rights) : calls_(calls) {
    const outcome how = calls_.make_beside(path, file_, made_);
    if (how != outcome::done)
      refuse_to_write(how);
    there_ = true;
    // Of the empty file: it is not too late for anything.
    if (rights == privacy::required) {
      const auto who = calls_.who_can(file_);
      if (who.others_can_read == known::yes || who.others_can_write == known::yes) {
        take_away();
        raise<io_failure>(error::no_rights_here);
      }
    }
  }
  new_file(const new_file&) = delete;
  new_file& operator=(const new_file&) = delete;
  ~new_file() { take_away(); }

  // False when the name was taken, which it cannot be with `replace`.
  bool finish(std::string_view path, std::span<const std::byte> content, bool replace) {
    outcome how = calls_.write(file_, content);
    if (how == outcome::done)
      how = calls_.flush(file_);
    if (how != outcome::done)
      refuse_to_write(how);
    file_ = {}; // Windows renames no open file
    how = calls_.give_name(made_, path, replace);
    if (how == outcome::exists && !replace)
      return false;
    if (how != outcome::done)
      refuse_to_write(how);
    there_ = false;
    if (calls_.flush_name(path) != outcome::done)
      raise<io_failure>(error::perhaps_lost);
    return true;
  }

private:
  void take_away() noexcept {
    file_ = {};
    if (std::exchange(there_, false))
      calls_.remove(made_);
  }

  C& calls_;
  typename C::file file_;
  typename C::name made_;
  bool there_ = false;
};

template <file_calls C>
void make(C& calls, std::string_view path, std::span<const std::byte> content, privacy rights) {
  if (!new_file<C>(calls, path, rights).finish(path, content, false))
    raise<state_conflict>(error::already_there);
}

template <file_calls C>
void replace(C& calls, std::string_view path, std::span<const std::byte> content, privacy rights) {
  (void)new_file<C>(calls, path, rights).finish(path, content, true);
}

// `draw()` is called at most once.
template <file_calls C, std::invocable Draw>
bytes read_or_make(C& calls, std::string_view path, Draw&& draw) {
  if (auto there = read_closed(calls, path))
    return std::move(*there);
  {
    new_file<C> made(calls, path, privacy::required);
    bytes drawn = draw();
    if (drawn.empty()) // the next start would refuse the file
      raise<invalid_argument>(error::nothing_to_keep);
    if (made.finish(path, drawn, false))
      return drawn;
  }
  // Somebody made it in the meantime, and it is whole; or it is a link that leads nowhere.
  auto there = read_closed(calls, path);
  if (!there)
    raise<io_failure>(error::cannot_read);
  // Whoever made it may not have come to this yet, and what is returned here has to stay.
  if (calls.flush_name(path) != outcome::done)
    raise<io_failure>(error::perhaps_lost);
  return std::move(*there);
}

} // namespace file_steps

} // namespace vtr::secrets
