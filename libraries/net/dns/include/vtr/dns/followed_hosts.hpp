// The hosts file that a system_resolver follows: its names, and while a new text is read and
// gone through, the old ones. A part for searching_resolver.hpp's two resolvers.
//
// The new text is read and its table made in steps, each short, by whoever calls `step`: the
// lookups that wait for it. So one that is given up loses nothing, as the next goes on.
//
// `File` is an open file. It moves, and closes itself. It has
//   - `was`, which file it is: a value with its `size`, that of no file when default-made;
//   - `std::size_t read(std::span<char>)`, which gives 0 at the end, and always when there was
//     no file, and throws a vtr::failure.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/dns/files_error.hpp>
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

// A hosts file's names, and the newer text that is loading, if there is one.
template <class File>
class followed_hosts {
public:
  static constexpr std::size_t max_file = 8 * 1024 * 1024; // 8 MiB

  explicit followed_hosts(const random::key& secret) noexcept : secret_(secret) {}

  // The names of the last file that was gone through, and which file that was.
  [[nodiscard]] const hosts_table& names() const noexcept { return names_; }
  [[nodiscard]] const auto& was() const noexcept { return was_; }
  // Whether there is a newer text, for which steps are to do.
  [[nodiscard]] bool loading() const noexcept { return !next_.empty(); }

  // Reads the file now, to its end, in place of one that is loading. The steps that are left
  // are those of its table. Throws as read_part does, and then nothing has changed.
  void take(File from) {
    std::string text;
    while (!read_part(from, text, max_file)) {
    }
    std::vector<newer> next;
    next.push_back({std::move(from), {}, hosts_table(std::move(text), secret_), true});
    next_ = std::move(next);
    finish_if_ready();
  }
  // Reads the file in the steps that follow. Throws: std::bad_alloc.
  void begin(File from) { next_.push_back({std::move(from), {}, {}, false}); }

  // One step, while `loading()`. True when it read the end of a text. Throws as read_part does.
  // After a std::bad_alloc the step may be tried again; after a failure, `give_up`.
  bool step() {
    newer& to = next_.front();
    const bool had_read = to.read;
    if (to.read) {
      to.names.step();
    } else if (read_part(to.from, to.text, max_file)) {
      to.names = hosts_table(std::move(to.text), secret_);
      to.read = true;
    }
    const bool read = to.read;
    finish_if_ready();
    return read && !had_read;
  }
  // Keeps the old names.
  void give_up() noexcept { next_.clear(); }

private:
  struct newer {
    File from;
    std::string text; // as much as was read, until all is
    hosts_table names;
    bool read; // whether `names` has the text
  };

  void finish_if_ready() noexcept {
    if (!next_.front().read || !next_.front().names.ready())
      return;
    names_ = std::move(next_.front().names);
    was_ = next_.front().from.was;
    next_.clear();
  }

  random::key secret_;
  hosts_table names_;
  decltype(File::was) was_{};
  std::vector<newer> next_; // one while there is a newer text, on the heap for as long
};

} // namespace vtr::dns
