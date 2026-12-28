// For whoever brings secrets to a system: what calls.hpp promises of files, over the few calls
// that a system has to give (`file_calls`). secrets-linux and secrets-windows are made of it, and
// the tests, whose files fail at each step.
//
// What is there under the name, and what a program gets:
//
//   nothing                             the secret is made
//   a whole file of this user's         it is read, and returned once its name is on the disk
//   an empty one                        error::empty, and it stays
//   cut, or zeros                       it is read; a key type refuses it (from_bytes)
//   others can read or change it, or    the reason that the system gives (`rights`); the
//     it is another user's                administrator is no other
//   others may write in its folder      error::folder_is_open; a folder where only a file's owner
//                                         may take it away is no such one
//   the system does not say who can     it is read
//   a folder, a pipe, no right          error::cannot_read
//   a link to a file                    that file; `replace` changes that file too
//   a link to nothing, or one that      error::cannot_read, and nothing is drawn
//     the system cannot follow
//   for the administrator, a link that  error::folder_is_open
//     another user may have made
//   another program makes it just now   that program's
//
// And while it is made:
//
//   a disk without rights               error::no_rights_here, before the secret is drawn
//   no room, at any step                error::disk_full, and the new file is taken away
//   no right to make a file             error::cannot_write
//   the end of the program at any step  the name is there with all of it, or not at all; what is
//                                         left beside it goes with a later call
//   the end while a person is asked     nothing is left
//   a cut after the name is given       it stays: the folder is written before this returns, or
//                                         error::perhaps_lost. Windows has no such call for a
//                                         folder (secrets-windows' README)
//   the new file is swept meanwhile     it is made once more: the program was held up for a minute
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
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
  nothing,  // no file has the name
  exists,   // a file has the name
  full,     // no room on the disk
  too_long, // no file can have such a name
  failed,   // anything else
};

// Who can use an open file, beside its user and the administrator.
struct rights {
  known others_can_read;
  known others_can_write;
  // What to tell a person when either is yes.
  error because = error::others_can_use;
};

// The calls of a system. `file` is an open file, which is closed when it goes; `name` is what the
// system calls the new file. None throws but for memory.
template <class C>
concept file_calls =
    std::movable<typename C::file> && std::default_initializable<typename C::name> &&
    requires(C& calls, typename C::file& file, typename C::name& made,
             const typename C::name& its_name, std::string_view path, std::span<std::byte> room,
             std::span<const std::byte> content, bool replace, bool group_meant) {
      // For reading: done, nothing (also when the folder is not there), too_long, or failed, which
      // it is for all that is no file. A pipe does not hold it up.
      { calls.open(path, file) } -> std::same_as<outcome>;
      // `group_meant`: the group of the file, or of the folder, is no other.
      { calls.who_can(file, group_meant) } -> std::same_as<rights>;
      // Whether others can put another file at `path`: in its folder, and when it is a link, in the
      // folder of each file on the way.
      { calls.others_in_folder(path, group_meant) } -> std::same_as<known>;
      // Where `path` leads when it is a link, whether or not something is there; else `path`.
      // Nothing when that cannot be told, or nobody should go there.
      { calls.follow(path) } -> std::same_as<std::optional<std::string>>;
      // The next bytes, none at the end; nothing when it failed.
      { calls.read(file, room) } -> std::same_as<std::optional<std::size_t>>;
      // A new file in the folder of `path`, for this user alone if the disk knows rights, under a
      // drawn name that nobody else uses, open for writing.
      { calls.make_beside(path, file, made) } -> std::same_as<outcome>;
      { calls.write(file, content) } -> std::same_as<outcome>; // all of it
      { calls.flush(file) } -> std::same_as<outcome>;          // to the disk itself
      // Gives the closed file the name `path`. In one step: at no moment is there half of it, and
      // without `replace` it ends with `exists` when anything has the name. `nothing`: the closed
      // file is gone, or the folder.
      { calls.give_name(its_name, path, replace) } -> std::same_as<outcome>;
      { calls.flush_name(path) } -> std::same_as<outcome>; // the folder, to the disk itself
      { calls.remove(its_name) };
      // Removes what make_beside made for `path` and nobody finished or removed for a minute.
      { calls.sweep(path) };
    };

// The names of the new files that a system makes: NAME.0123456789abcdef.new, with 16 drawn digits.
// Works for the letters of any system.
namespace new_name {
inline constexpr std::size_t digits = 16;
inline constexpr std::string_view ending = ".new";
inline constexpr std::size_t added = 1 + digits + ending.size();

// What is put behind NAME.
template <class Char>
std::basic_string<Char> drawn(std::span<const std::byte, digits / 2> from) {
  std::basic_string<Char> out(1, Char('.'));
  for (const std::byte one : from)
    for (const std::byte half : {one >> 4, one & std::byte{15}})
      out += Char("0123456789abcdef"[std::to_integer<unsigned>(half)]);
  out.append(ending.begin(), ending.end());
  return out;
}
// Whether `name` is such a one for the file `of`.
template <class Char>
bool is_one(std::basic_string_view<Char> name, std::basic_string_view<Char> of) noexcept {
  if (name.size() != of.size() + added || !name.starts_with(of) || name[of.size()] != Char('.'))
    return false;
  const auto behind = name.substr(of.size() + 1);
  return std::ranges::all_of(behind.substr(0, digits),
                             [](Char c) {
                               return (c >= Char('0') && c <= Char('9')) ||
                                      (c >= Char('a') && c <= Char('f'));
                             }) &&
         std::ranges::equal(behind.substr(digits), ending);
}
} // namespace new_name

namespace file_steps {

[[noreturn]] inline void refuse_to_write(outcome why) {
  if (why == outcome::full)
    raise<out_of_space>(error::disk_full);
  if (why == outcome::too_long)
    raise<invalid_argument>(error::name_too_long);
  raise<io_failure>(error::cannot_write);
}
// Of a file that others can use.
[[noreturn]] inline void refuse_to_use(error why) {
  if (why == error::no_rights_here)
    raise<io_failure>(why);
  raise<state_conflict>(why);
}

// One name of a file or a folder, and no path. Throws: `invalid_argument`.
inline void check_one_name(std::string_view name) {
  if (name.empty() || name == "." || name == ".." || std::ranges::any_of(name, [](char c) {
        return c == '/' || c == '\\' || c == ':' || static_cast<unsigned char>(c) < 0x20;
      }))
    raise<invalid_argument>(errc::invalid_argument);
}

// Opens the file; false when there is none.
template <file_calls C>
bool open(C& calls, std::string_view path, typename C::file& file) {
  const outcome how = calls.open(path, file);
  if (how == outcome::nothing)
    return false;
  if (how == outcome::too_long)
    raise<invalid_argument>(error::name_too_long);
  if (how != outcome::done)
    raise<io_failure>(error::cannot_read);
  return true;
}

// Who can use the open file, or put another one at `path`.
template <file_calls C>
rights who_can_use(C& calls, std::string_view path, const typename C::file& file,
                   bool group_meant = false) {
  rights who = calls.who_can(file, group_meant);
  const bool closed = who.others_can_read != known::yes && who.others_can_write != known::yes;
  if (calls.others_in_folder(path, group_meant) == known::yes) {
    who.others_can_write = known::yes;
    if (closed)
      who.because = error::folder_is_open;
  }
  return who;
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
  const rights who = who_can_use(calls, path, file);
  return found{fill(calls, file, room), who.others_can_read, who.others_can_write, who.because};
}

// All that the file has, and who can use it.
struct whole {
  bytes content;
  rights who;
};
template <file_calls C>
std::optional<whole> read_whole(C& calls, std::string_view path, std::size_t most,
                                bool group_meant = false) {
  typename C::file file;
  if (!open(calls, path, file))
    return std::nullopt;
  const rights who = who_can_use(calls, path, file, group_meant);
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
  return whole{room.resized(size), who};
}

template <file_calls C>
std::optional<kept> read(C& calls, std::string_view path, std::size_t most) {
  auto there = read_whole(calls, path, most);
  if (!there)
    return std::nullopt;
  return kept{std::move(there->content), there->who.others_can_read, there->who.others_can_write,
              there->who.because};
}

// The content of a file that only this user can use, or nothing. It is there to stay: a program
// that found it may be faster than the one that made it, which has not come to the folder yet.
template <file_calls C>
std::optional<bytes> read_closed(C& calls, std::string_view path, bool group_meant = false) {
  auto there = read_whole(calls, path, most_secret, group_meant);
  if (!there)
    return std::nullopt;
  if (there->who.others_can_read == known::yes || there->who.others_can_write == known::yes)
    refuse_to_use(there->who.because);
  if (there->content.empty())
    raise<malformed_data>(error::empty);
  const auto real = calls.follow(path);
  if (!real || calls.flush_name(*real) != outcome::done)
    raise<io_failure>(error::perhaps_lost);
  return std::move(there->content);
}

// A new file until it has its name; without one it is taken away. It is made beside `path`; `given`
// is the path that the program has, which may be a link to that one.
template <file_calls C>
class new_file {
public:
  new_file(C& calls, std::string_view path, std::string_view given, privacy rights)
      : calls_(calls), path_(path), given_(given), rights_(rights) {
    begin();
  }
  new_file(const new_file&) = delete;
  new_file& operator=(const new_file&) = delete;
  ~new_file() { take_away(); }

  // False when the name was taken, which it cannot be with `replace`.
  bool finish(std::span<const std::byte> content, bool replace) {
    outcome how = put(content, replace);
    // Another program swept the file while this one was held up for a minute.
    if (how == outcome::nothing) {
      take_away();
      begin();
      how = put(content, replace);
    }
    if (how == outcome::exists && !replace)
      return false;
    if (how != outcome::done)
      refuse_to_write(how);
    there_ = false;
    if (calls_.flush_name(path_) != outcome::done)
      raise<io_failure>(error::perhaps_lost);
    calls_.sweep(path_);
    return true;
  }

private:
  void begin() {
    const outcome how = calls_.make_beside(path_, file_, made_);
    if (how != outcome::done)
      refuse_to_write(how);
    there_ = true;
    if (rights_ == privacy::if_possible)
      return;
    // Of the empty file: it is not too late for anything.
    const bool group_meant = rights_ == privacy::with_group;
    const auto who = calls_.who_can(file_, group_meant);
    const bool open = who.others_can_read == known::yes || who.others_can_write == known::yes;
    if (open || calls_.others_in_folder(given_, group_meant) == known::yes) {
      take_away();
      refuse_to_use(open ? error::no_rights_here : error::folder_is_open);
    }
  }
  // Fills the file and gives it its name.
  outcome put(std::span<const std::byte> content, bool replace) {
    outcome how = calls_.write(file_, content);
    if (how == outcome::done)
      how = calls_.flush(file_);
    if (how != outcome::done)
      refuse_to_write(how);
    file_ = {}; // Windows renames no open file
    return calls_.give_name(made_, path_, replace);
  }
  void take_away() noexcept {
    file_ = {};
    if (std::exchange(there_, false))
      calls_.remove(made_);
  }

  C& calls_;
  std::string_view path_, given_;
  privacy rights_;
  typename C::file file_;
  typename C::name made_;
  bool there_ = false;
};

template <file_calls C>
void make(C& calls, std::string_view path, std::span<const std::byte> content, privacy rights) {
  if (!new_file<C>(calls, path, path, rights).finish(content, false))
    raise<state_conflict>(error::already_there);
}

// Of a link that cannot be followed, or should not be.
template <file_calls C>
[[noreturn]] void refuse_link(C& calls, std::string_view path, bool group_meant, error otherwise) {
  if (calls.others_in_folder(path, group_meant) == known::yes)
    refuse_to_use(error::folder_is_open);
  raise<io_failure>(otherwise);
}

template <file_calls C>
void replace(C& calls, std::string_view path, std::span<const std::byte> content, privacy rights) {
  const auto real = calls.follow(path);
  if (!real)
    refuse_link(calls, path, rights == privacy::with_group, error::cannot_write);
  (void)new_file<C>(calls, *real, path, rights).finish(content, true);
}

// `draw()` is called at most once. `rights` is not if_possible.
template <file_calls C, std::invocable Draw>
detail::answer read_or_make(C& calls, std::string_view path, Draw&& draw,
                            privacy rights = privacy::required) {
  const bool group_meant = rights == privacy::with_group;
  if (auto there = read_closed(calls, path, group_meant)) {
    if (const auto real = calls.follow(path))
      calls.sweep(*real);
    return {std::move(*there), false};
  }
  if (calls.follow(path) != path) // a link to nothing, where nothing can be made
    refuse_link(calls, path, group_meant, error::cannot_read);
  // Tries first whether a file for this user alone can be made, and takes it away again: `draw` may
  // ask a person, and must not do it in vain; and that person may end the program.
  {
    const new_file<C> trial(calls, path, path, rights);
  }
  bytes drawn = draw();
  if (drawn.empty()) // the next start would refuse the file
    raise<invalid_argument>(error::nothing_to_keep);
  if (new_file<C>(calls, path, path, rights).finish(drawn, false))
    return {std::move(drawn), true};
  // Somebody made it in the meantime, and it is whole; or a link that leads nowhere.
  auto there = read_closed(calls, path, group_meant);
  if (!there)
    raise<io_failure>(error::cannot_read);
  return {std::move(*there), false};
}

} // namespace file_steps

} // namespace vtr::secrets
