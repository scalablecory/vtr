// The hosts file that a system_resolver follows: its names, and while a new text is read and
// gone through, the old ones. A part for searching_resolver.hpp's two resolvers.
//
// The new text is read and its table made in steps, each short, by whoever calls `step`: the
// lookups that wait for it. So one that is given up loses nothing, as the next goes on.
//
// The object is a short file's text and which file it is. A table (hosts_table.hpp), and a file
// that is being read, are behind one pointer, which is null without them.
//
// `File` is an open file. It moves, and closes itself. It has
//   - `was`, which file it is: a value with its `size`, that of no file when default-made;
//   - `std::size_t read(std::span<char>)`, which gives 0 at the end, and always when there was
//     no file, and throws a vtr::failure.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/dns/files_error.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/hosts_table.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::dns {

// Reads the next 16 KiB of `from` to the end of `text`; true at the file's end. Throws: what
// `from` throws, out_of_space (too_large) for more than `most` bytes, and std::bad_alloc.
template <class File>
bool read_part(File& from, std::string& text, std::size_t most) {
  constexpr std::size_t part = 16 * 1024;
  if (text.empty()) // all at once, so that no later part copies what is there
    text.reserve(std::min<std::size_t>(from.was.size, most) + part + 1);
  const std::size_t before = text.size();
  std::size_t size = before;
  text.resize(before + part);
  bool end = false;
  while (!end && size < text.size()) {
    const std::size_t got = from.read(std::span(text).subspan(size));
    size += got;
    end = got == 0;
  }
  text.resize(size);
  if (size > most)
    raise<out_of_space>(files_error::too_large);
  if (end && size <= part)
    text.shrink_to_fit(); // a short text keeps no more than its own memory
  return end;
}

// What a step of a followed_hosts did.
enum class hosts_step : std::uint8_t {
  done,      // its part of the work
  read,      // that, and it came to the end of a file
  no_memory, // nothing, for lack of memory for the table: the text is searched whole until then
};

// A hosts file's names, and the newer text that is loading, if there is one.
template <class File>
class followed_hosts {
public:
  static constexpr std::size_t max_file = 8 * 1024 * 1024; // 8 MiB

  // No names.
  followed_hosts() noexcept = default;
  followed_hosts(const followed_hosts&) = delete;
  followed_hosts& operator=(const followed_hosts&) = delete;
  ~followed_hosts() { delete more_; }

  // What find_in_hosts says of the last file that was gone through, or that had no memory for
  // its table.
  [[nodiscard]] result find(std::string_view name, family kind) const noexcept {
    if (!has_long_text())
      return find_in_hosts(text_, name, kind);
    const hosts_table& names = more_->names;
    return names.ready() ? names.find(name, kind) : find_in_hosts(names.text(), name, kind);
  }
  // Which file that was.
  [[nodiscard]] const auto& was() const noexcept { return was_; }
  // Whether a newer file was begun and is not in use yet.
  [[nodiscard]] bool has_newer() const noexcept { return more_ && more_->next; }
  // Whether there are steps to do: for a newer file, or for a table that had no memory.
  [[nodiscard]] bool loading() const noexcept {
    return has_newer() || (has_long_text() && !more_->names.ready());
  }

  // Reads the file now, to its end, in place of one that is loading. The steps that are left
  // are those of its table, whose hash `secret` keys. Throws as read_part does, and then
  // nothing has changed.
  void take(File from, const random::key& secret) {
    std::string text;
    while (!read_part(from, text, max_file)) {
    }
    if (text.size() <= hosts_table::searched_whole)
      use_short(std::move(text), from.was);
    else
      make_next({std::move(from), secret, {}, hosts_table(std::move(text), secret), true});
  }
  // Reads the file in the steps that follow. Throws: std::bad_alloc, and then nothing has
  // changed.
  void begin(File from, const random::key& secret) {
    make_next({std::move(from), secret, {}, {}, false});
  }

  // One step, while `loading()`. Throws as read_part does, and then `give_up` is to be called.
  // After `no_memory` the next step tries the same again.
  hosts_step step() {
    if (!more_->next)
      return step_of(more_->names);
    newer& to = *more_->next;
    if (to.read) {
      const hosts_step how = step_of(to.names);
      if (to.names.ready() || how == hosts_step::no_memory)
        use_long(to);
      return how;
    }
    if (!read_part(to.from, to.text, max_file))
      return hosts_step::done;
    if (to.text.size() <= hosts_table::searched_whole) {
      use_short(std::move(to.text), to.from.was);
    } else {
      to.names = hosts_table(std::move(to.text), to.secret);
      to.read = true;
    }
    return hosts_step::read;
  }
  // Keeps the old names.
  void give_up() noexcept {
    if (has_long_text())
      more_->next.reset();
    else
      drop_more();
  }

private:
  struct newer {
    File from;
    random::key secret; // for `names`
    std::string text;   // as much as was read, until all is
    hosts_table names;
    bool read; // whether `names` has the text
  };
  // What a short file does without, while none is read.
  struct more {
    hosts_table names; // of the file in use, if that is a long one: then `text_` is empty
    std::optional<newer> next;
  };

  [[nodiscard]] bool has_long_text() const noexcept {
    return more_ && !more_->names.text().empty();
  }
  static hosts_step step_of(hosts_table& names) {
    try {
      names.step();
      return hosts_step::done;
    } catch (const std::bad_alloc&) {
      return hosts_step::no_memory;
    }
  }

  void make_next(newer next) {
    if (!more_)
      more_ = new more;
    more_->next.emplace(std::move(next));
  }
  // `text` may be of `more_`, which goes last.
  void use_short(std::string&& text, const decltype(File::was)& was) noexcept {
    text_ = std::move(text);
    was_ = was;
    drop_more();
  }
  void use_long(newer& from) noexcept {
    text_ = std::string();
    was_ = from.from.was;
    more_->names = std::move(from.names);
    more_->next.reset();
  }
  void drop_more() noexcept { delete std::exchange(more_, nullptr); }

  std::string text_; // of a short file
  decltype(File::was) was_{};
  more* more_ = nullptr; // owned
};

// known_here (hosts.hpp) with a followed file in place of the text.
template <class File>
std::optional<result> known_here(std::string_view name, family kind,
                                 const followed_hosts<File>& hosts, time::instant now) noexcept {
  return detail::known_with(name, kind, now, [&] { return hosts.find(name, kind); });
}

} // namespace vtr::dns
