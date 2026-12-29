// A drive's calls on files. The declarations and contracts are in `../drive.hpp`, which
// includes this file at its end.
//
// How keep() replaces a file (decision 0245 items 14 to 17). The new bytes go whole into a file
// beside the old one, whose name has their CRC-32. Then the old one is removed, and then the new
// one gets its name; each step is safe before the next. So whatever a cut leaves is read by one
// rule: **the file at the path when it has bytes, else the one beside it when its bytes have the
// checksum of its name.** That is also right after a rename that was broken off and repaired, which
// may leave either name with the file and the other one empty. exFAT adds a case: a cut can tear
// the entry of the file at the path, which is `corrupt` until a repair. load() then takes the one
// beside it, if that is whole, and else says corrupt.
//
// After a failure of the device that may pass, a change is made again on a new mount: the volume
// was marked by the first try, so the mount repairs it, and nothing of that try is left over.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/charconv/hex.hpp>
#include <vtr/core/crc32.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/core/utf16.hpp>
#include <vtr/drive/drive.hpp>

namespace vtr::drive {

namespace detail {

// Whether a volume whose letters have these capitals takes the two for one name.
constexpr bool same_text(std::string_view a, std::string_view b, auto capital) noexcept {
  utf16_reader first(a), second(b);
  for (char16_t one = 0, other = 0;;) {
    const bool more = first.next(one);
    if (second.next(other) != more)
      return false;
    if (!more)
      return !first.bad() && !second.bad();
    if (capital(one) != capital(other))
      return false;
  }
}

// Whether a path can end with it and mean that entry. On a stranger's card a name may be anything,
// and one with a slash in it would be the path of another file.
constexpr bool is_a_name(std::string_view text) noexcept {
  return !text.empty() && text != "." && text != ".." &&
         text.find_first_of(std::string_view("/\0", 2)) == std::string_view::npos;
}

// The directory of a path, and the name in it.
struct split_path {
  std::string_view directory, name;
};
constexpr split_path split(std::string_view path) noexcept {
  const std::size_t slash = path.rfind('/');
  if (slash == std::string_view::npos)
    return {{}, path};
  return {path.substr(0, slash), path.substr(slash + 1)};
}

// The checksum in the name of a file beside `name`, if it is one: "<name>.1A2B3C4D.new".
constexpr std::optional<std::uint32_t>
checksum_beside(std::string_view found, std::string_view name, auto capital) noexcept {
  constexpr std::string_view end = ".new";
  if (found.size() < 1 + 8 + end.size())
    return std::nullopt;
  const std::size_t size = found.size() - (1 + 8 + end.size()); // a capital can have more bytes
  if (found[size] != '.' || !same_text(found.substr(size + 9), end, capital) ||
      !same_text(found.substr(0, size), name, capital))
    return std::nullopt;
  const auto checksum = charconv::hex_to_integer<std::uint32_t>(found.substr(size + 1, 8));
  if (!checksum)
    return std::nullopt;
  return *checksum;
}

} // namespace detail

// --- the public calls ---

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::append(std::string_view path,
                                                 std::span<const std::byte> bytes) {
  co_await turns_.wait();
  call now(*this);
  cause failed = co_await begin(now, &to_write);
  if (!failed) {
    std::optional<std::uint64_t> old_size;
    failed = co_await change([&] { return append_once(path, bytes, old_size); });
  }
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::keep(std::string_view path,
                                               std::span<const std::byte> bytes) {
  co_await turns_.wait();
  call now(*this);
  // `true`: the old file may be somebody else's there.
  cause failed = co_await begin(now, &to_write, true);
  if (!failed) {
    const std::uint32_t checksum = crc32(bytes);
    failed = co_await change([&] { return replace(path, bytes, checksum); });
  }
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<void> basic_drive<D, System, Clock>::make_directory(std::string_view path) {
  co_await turns_.wait();
  call now(*this);
  cause failed = co_await begin(now, &to_write);
  if (!failed)
    failed = co_await change([&] { return make_directory_once(path); });
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::remove(std::string_view path) {
  co_await turns_.wait();
  call now(*this);
  bool there = false;
  cause failed = co_await begin(now, &to_write, true); // as in keep()
  if (!failed)
    failed = co_await change([&] { return remove_once(path, there); });
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
  co_return there;
}

template <io::block_device D, class System, class Clock>
task<listing> basic_drive<D, System, Clock>::list(std::string_view path, list_options how) {
  co_await turns_.wait();
  call now(*this);
  listing files;
  cause failed = co_await begin(now, nullptr);
  if (!failed)
    failed = co_await list_into(path, how.at_most, files);
  failed = end_reading(now, failed);
  if (failed)
    detail::raise_cause(failed);
  co_return files;
}

template <io::block_device D, class System, class Clock>
task<std::uint64_t> basic_drive<D, System, Clock>::free_bytes() {
  co_await turns_.wait();
  call now(*this);
  std::uint64_t free = 0;
  cause failed = co_await begin(now, nullptr);
  if (!failed) {
    const auto counted = co_await count_free();
    if (counted)
      free = *counted;
    else
      failed = counted.error();
  }
  failed = end_reading(now, failed);
  if (failed)
    detail::raise_cause(failed);
  co_return free;
}

template <io::block_device D, class System, class Clock>
task<std::optional<std::span<std::byte>>>
basic_drive<D, System, Clock>::read(std::string_view path, std::uint64_t at,
                                    std::span<std::byte> memory) {
  VTR_ASSERT(!memory.empty()); // or a loop over a file would never end
  co_await turns_.wait();
  call now(*this);
  std::optional<std::size_t> size;
  cause failed = co_await begin(now, nullptr, at != 0);
  if (!failed) {
    const auto got = co_await read_from(path, at, memory);
    if (got)
      size = *got;
    else
      failed = got.error();
  }
  failed = end_reading(now, failed);
  if (failed)
    detail::raise_cause(failed);
  if (!size)
    co_return std::nullopt;
  co_return memory.first(*size);
}

template <io::block_device D, class System, class Clock>
task<std::optional<std::string_view>> basic_drive<D, System, Clock>::read(std::string_view path,
                                                                          std::uint64_t at,
                                                                          std::span<char> memory) {
  const auto bytes = co_await read(path, at, std::as_writable_bytes(memory));
  if (!bytes)
    co_return std::nullopt;
  co_return std::string_view(memory.data(), bytes->size());
}

template <io::block_device D, class System, class Clock>
task<std::optional<std::span<std::byte>>>
basic_drive<D, System, Clock>::load(std::string_view path, std::span<std::byte> memory) {
  co_await turns_.wait();
  call now(*this);
  std::optional<std::size_t> size;
  cause failed = co_await begin(now, nullptr);
  if (!failed) {
    const auto loaded = co_await load_from(path, memory);
    if (loaded)
      size = *loaded;
    else
      failed = loaded.error();
  }
  failed = end_reading(now, failed);
  if (failed)
    detail::raise_cause(failed);
  if (!size)
    co_return std::nullopt;
  co_return memory.first(*size);
}

template <io::block_device D, class System, class Clock>
task<std::optional<std::string_view>> basic_drive<D, System, Clock>::load(std::string_view path,
                                                                          std::span<char> memory) {
  const auto bytes = co_await load(path, std::as_writable_bytes(memory));
  if (!bytes)
    co_return std::nullopt;
  co_return std::string_view(memory.data(), bytes->size());
}

template <io::block_device D, class System, class Clock>
task<bool> basic_drive<D, System, Clock>::holds(std::string_view path) {
  co_await turns_.wait();
  call now(*this);
  bool there = false;
  cause failed = co_await begin(now, nullptr);
  if (!failed) {
    const auto found = co_await is_there(path);
    if (found)
      there = *found;
    else
      failed = found.error();
  }
  if (says_other_contents(failed))
    failed = cause{};
  failed = end_reading(now, failed);
  if (failed)
    detail::raise_cause(failed);
  co_return there;
}

// --- writing ---

// Makes what the program wrote through volume() safe, so that a failure after it is of the
// call's own bytes.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::sync_first() -> task<cause> {
  for (int left = tries;;) {
    const auto synced = co_await volume_.sync();
    if (synced)
      co_return cause{};
    const cause failed = why(synced.error());
    if (failed != cause(volume_error::io) || --left == 0)
      co_return failed;
    if (const cause gone = co_await same_medium())
      co_return gone;
  }
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::write(typename System::file& file, std::uint64_t at,
                                          std::span<const std::byte> bytes) -> task<cause> {
  while (!bytes.empty()) {
    const auto size = static_cast<std::uint32_t>(std::min<std::size_t>(bytes.size(), most_at_once));
    // A lease is of bytes that may change; the volume and the device only read these.
    vtr::lease piece =
        vtr::lease::borrow({const_cast<std::byte*>(bytes.data()), std::size_t{size}});
    piece.commit(size);
    auto writing = volume_.write(file, at, std::move(piece));
    const auto written = co_await std::move(writing);
    if (!written.first)
      co_return why(written.first.error());
    at += size;
    bytes = bytes.subspan(size);
  }
  co_return cause{};
}

template <io::block_device D, class System, class Clock>
template <class Once>
auto basic_drive<D, System, Clock>::change(Once once) -> task<cause> {
  if (only_to_read_)
    co_return last_failure_; // of the repair that open() tried
  if (volume_.read_only())
    co_return volume_error::read_only; // and settle(), which mounts for writing, has no reason
  struct stopping {
    basic_drive* of;
    explicit stopping(basic_drive& drive) noexcept : of(&drive) {
      of->window_.stop_at_failure(true);
    }
    stopping(const stopping&) = delete;
    stopping& operator=(const stopping&) = delete;
    ~stopping() { of->window_.stop_at_failure(false); }
  } const at_failure(*this);
  cause failed = co_await sync_first();
  if (failed)
    co_return failed;
  broken_off_ = true; // until end()
  for (int left = tries;;) {
    auto trying = once();
    failed = co_await std::move(trying);
    if (!may_try_again(failed) || --left == 0) {
      // Of a try that the volume refused, too, nothing may wait in memory.
      if (failed && !ends_mount(failed))
        (void)co_await volume_.sync();
      co_return failed;
    }
    failed = co_await mount_again();
    if (failed)
      co_return failed;
  }
}

// `old_size`: the file's length when the call began, once it is known.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::append_once(std::string_view path,
                                                std::span<const std::byte> bytes,
                                                std::optional<std::uint64_t>& old_size)
    -> task<cause> {
  // A keep() that was cut off may have left a file beside this one. If this one is empty, that has
  // its bytes. If not, it goes: a cut in this call may make the file look empty (FAT, a torn size)
  // or damaged (exFAT), and load() would take the other one for it.
  bool there = false;
  if (const cause failed = co_await tidy(path, there))
    co_return failed;
  auto file = co_await open_or_make(path);
  if (!file)
    co_return file.error();
  if (file->is_dir())
    co_return volume_error::is_dir;
  if (!old_size)
    old_size = file->size;
  if (file->size < *old_size)
    co_return error::changed;
  if (file->size > *old_size) { // a part of an earlier try
    if constexpr (!detail::tells_of_medium<D> && !detail::counts_medium<D> &&
                  !detail::keeps_medium<D>) {
      // Such a device cannot say whether this is the card of that try, and on a copy of it these
      // can be somebody's last lines.
      const auto own = co_await goes_on_with(*file, *old_size, bytes);
      if (!own)
        co_return own.error();
      if (!*own)
        co_return error::was_away;
    }
    if (const cause failed = co_await cut(*file, *old_size))
      co_return failed;
  }
  const cause failed = co_await write(*file, *old_size, bytes);
  if (failed)
    co_return failed;
  const auto synced = co_await volume_.sync();
  co_return synced ? cause{} : why(synced.error());
}

// Whether all that the file has from `at` on is the beginning of `bytes`.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::goes_on_with(typename System::file& file, std::uint64_t at,
                                                 std::span<const std::byte> bytes)
    -> task<step_result<bool>> {
  if (file.size - at > bytes.size())
    co_return false;
  bytes = bytes.first(static_cast<std::size_t>(file.size - at));
  while (!bytes.empty()) {
    const auto got = co_await read_bytes(file, at, work().subspan(name_bytes));
    if (!got)
      co_return std::unexpected(got.error());
    if (!std::ranges::equal(work().subspan(name_bytes, *got), bytes.first(*got)))
      co_return false;
    at += *got;
    bytes = bytes.subspan(*got);
  }
  co_return true;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::make_directory_once(std::string_view path) -> task<cause> {
  for (std::size_t at = 0;;) {
    while (at < path.size() && path[at] == '/')
      ++at;
    if (at == path.size())
      break;
    while (at < path.size() && path[at] != '/')
      ++at;
    const std::string_view one = path.substr(0, at);
    const auto made = co_await volume_.mkdir(one);
    if (made)
      continue;
    if (made.error() != volume_error::exists)
      co_return why(made.error());
    const auto there = co_await open_file(one);
    if (!there)
      co_return there.error();
    if (!there->is_dir())
      co_return volume_error::not_dir;
  }
  const auto synced = co_await volume_.sync();
  co_return synced ? cause{} : why(synced.error());
}

// `out_there` stays true once a try has found the file.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::remove_once(std::string_view path, bool& out_there)
    -> task<cause> {
  // First the bytes come to one name. In any other order a cut could leave a part of them: the
  // old file without its new bytes, or an empty one.
  bool there = false;
  cause failed = co_await tidy(path, there);
  if (failed == cause(volume_error::is_dir)) {
    failed = cause{};
    there = true;
  }
  if (!failed && there) {
    out_there = true;
    failed = co_await remove_file(path);
  }
  if (failed)
    co_return failed;
  const auto synced = co_await volume_.sync();
  co_return synced ? cause{} : why(synced.error());
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::replace(std::string_view path, std::span<const std::byte> bytes,
                                            std::uint32_t checksum) -> task<cause> {
  bool there = false; // a file at the path
  cause failed = co_await tidy(path, there);
  if (failed)
    co_return failed;
  const std::string_view beside = name_beside(path, checksum);
  if (beside.empty())
    co_return volume_error::invalid_name;
  {
    auto file = co_await open_or_make(beside, true);
    if (!file)
      co_return file.error();
    if (file->is_dir()) // somebody's, and it stays
      co_return volume_error::is_dir;
    failed = co_await write(*file, 0, bytes);
  }
  if (!failed) {
    const auto synced = co_await volume_.sync();
    if (!synced)
      failed = why(synced.error());
  }
  if (failed) {
    if (!may_try_again(failed) && failed.from == cause::origin::volume) // it is full
      (void)co_await remove_file(beside);
    co_return failed;
  }
  if (there)
    failed = co_await remove_file(path);
  if (!failed)
    failed = co_await rename_file(beside, path);
  if (failed)
    co_return failed;
  // The removed names' last marks: nothing may wait in memory when a call has returned.
  const auto synced = co_await volume_.sync();
  co_return synced ? cause{} : why(synced.error());
}

// Ends what a cut left of an earlier keep(): with bytes at the path a file beside it is of no
// use; without, a whole one beside it is the file, and gets its name.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::tidy(std::string_view path, bool& there) -> task<cause> {
  for (unsigned number = 0;; ++number) {
    bool is_protected = false;
    const auto size = co_await size_of(path, &is_protected);
    if (!size)
      co_return size.error();
    if (is_protected) // a camera's lock on a picture: the volume itself refuses only a write
      co_return volume_error::read_only;
    there = size->has_value();
    const auto found = co_await find_beside(path, 0);
    if (!found)
      co_return found.error();
    if (!*found)
      co_return cause{};
    if (number == most_beside)
      co_return volume_error::corrupt;
    const std::string_view beside = name_beside(path, **found);
    if (beside.empty())
      co_return volume_error::invalid_name;
    bool is_the_file = false;
    if (!there || **size == 0) {
      const auto file = co_await open_file(beside);
      const auto whole = co_await is_whole(file, **found);
      if (!whole)
        co_return whole.error();
      is_the_file = *whole;
    }
    cause failed;
    if (!is_the_file || there) // of the two, the one that goes
      failed = co_await remove_file(is_the_file ? path : beside);
    if (!failed && is_the_file)
      failed = co_await rename_file(beside, path);
    if (failed)
      co_return failed;
  }
}

// --- the volume's calls that look up a name ---

// Clang puts a call that is awaited at once into its caller's frame, once for each place, and
// these take up to 8 KB with FAT and 13 with exFAT. Here each is there once, and only while it
// runs.

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::open_file(std::string_view path, bool write)
    -> task<step_result<typename System::file>> {
  const auto opened = co_await volume_.open_existing(path, write);
  if (!opened)
    co_return std::unexpected(why(opened.error()));
  co_return *opened;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::cut(typename System::file& file, std::uint64_t size)
    -> task<cause> {
  const auto done = co_await volume_.truncate(file, size);
  co_return done ? cause{} : why(done.error());
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::make_file(std::string_view path) -> task<cause>
  requires requires(volume_type& volume) { volume.create(path); }
{
  const auto made = co_await volume_.create(path);
  co_return made ? cause{} : why(made.error());
}

// Opens the file, and makes it when it is not there. FAT makes one with create(), so that a power
// cut leaves none under a short name. An exFAT file has only one name.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::open_or_make(std::string_view path, bool empty)
    -> task<step_result<typename System::file>> {
  if constexpr (requires { volume_.create(path); }) {
    for (bool made = false;; made = true) {
      auto file = co_await open_file(path, true);
      if (file && empty && !file->is_dir() && file->size != 0)
        if (const cause failed = co_await cut(*file, 0))
          co_return std::unexpected(failed);
      if (made || file || file.error() != cause(volume_error::not_found))
        co_return file;
      if (const cause failed = co_await make_file(path))
        co_return std::unexpected(failed);
    }
  } else {
    const auto opened = co_await volume_.open(path, {.create = true, .truncate = empty});
    if (!opened)
      co_return std::unexpected(why(opened.error()));
    co_return *opened;
  }
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::remove_file(std::string_view path) -> task<cause> {
  const auto removed = co_await volume_.remove(path);
  co_return removed ? cause{} : why(removed.error());
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::rename_file(std::string_view from, std::string_view to)
    -> task<cause> {
  const auto renamed = co_await volume_.rename(from, to);
  co_return renamed ? cause{} : why(renamed.error());
}

// --- reading ---

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::whole_file(std::string_view path, std::size_t most)
    -> task<step_result<std::string_view>> {
  const auto size = co_await size_of(path);
  // Its entry may be the one that a cut in keep() tore, after the bytes beside it were whole.
  const bool damaged = !size && size.error() == cause(volume_error::corrupt);
  if (!size && !damaged)
    co_return std::unexpected(size.error());
  std::string_view from = path;
  if (damaged || size->value_or(0) == 0) {
    bool longer = false; // one beside it has more than `most` bytes
    for (unsigned number = 0;; ++number) {
      const auto found = co_await find_beside(path, number);
      if (!found)
        co_return std::unexpected(found.error());
      if (!*found) {
        if (longer)
          co_return std::unexpected(cause(error::too_long));
        if (damaged)
          co_return std::unexpected(size.error());
        co_return *size ? path : std::string_view{}; // an empty file is one
      }
      if (number == most_beside)
        co_return std::unexpected(cause(volume_error::corrupt));
      from = name_beside(path, **found);
      if (from.empty())
        continue;
      // Not read for its checksum: `most` is the limit on what a stranger's file may cost.
      const auto length = co_await size_of(from);
      if (!length)
        co_return std::unexpected(length.error());
      if (length->value_or(0) > most) {
        longer = true;
        continue;
      }
      const auto file = co_await open_file(from);
      const auto whole = co_await is_whole(file, **found);
      if (!whole)
        co_return std::unexpected(whole.error());
      if (*whole)
        break;
    }
  }
  co_return from;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::load_from(std::string_view path, std::span<std::byte> memory)
    -> task<step_result<std::optional<std::size_t>>> {
  const auto from = co_await whole_file(path, memory.size());
  if (!from)
    co_return std::unexpected(from.error());
  if (from->empty())
    co_return std::optional<std::size_t>{};
  auto file = co_await open_file(*from);
  if (!file)
    co_return std::unexpected(file.error());
  if (file->size > memory.size())
    co_return std::unexpected(cause(error::too_long));
  const auto got = co_await read_bytes(*file, 0, memory);
  if (!got)
    co_return std::unexpected(got.error());
  co_return std::optional<std::size_t>(*got);
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::read_from(std::string_view path, std::uint64_t at,
                                              std::span<std::byte> memory)
    -> task<step_result<std::optional<std::size_t>>> {
  const auto from = co_await whole_file(path, most_checked);
  if (!from)
    co_return std::unexpected(from.error());
  if (from->empty())
    co_return std::optional<std::size_t>{};
  auto file = co_await open_file(*from);
  if (!file)
    co_return std::unexpected(file.error());
  if (at >= file->size)
    co_return std::optional<std::size_t>{};
  const auto got = co_await read_bytes(*file, at, memory);
  if (!got)
    co_return std::unexpected(got.error());
  co_return std::optional<std::size_t>(*got);
}

// Fills `memory` with the file's bytes from `at` on, or as much as there is. How many that were.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::read_bytes(typename System::file& file, std::uint64_t at,
                                               std::span<std::byte> memory)
    -> task<step_result<std::size_t>> {
  const auto length =
      static_cast<std::size_t>(std::min<std::uint64_t>(memory.size(), file.size - at));
  for (std::size_t done = 0; done < length;) {
    const std::size_t rest = std::min<std::size_t>(length - done, most_at_once);
    auto reading = volume_.read(file, at + done, vtr::lease::borrow(memory.subspan(done, rest)));
    const auto got = co_await std::move(reading);
    if (!got.first)
      co_return std::unexpected(why(got.first.error()));
    if (*got.first == 0)
      co_return std::unexpected(cause(volume_error::corrupt));
    done += *got.first;
  }
  co_return length;
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::list_into(std::string_view path, std::size_t at_most,
                                              listing& out) -> task<cause> {
  const auto directory = co_await open_directory(path);
  if (!directory)
    co_return directory.error();
  if (!*directory)
    co_return cause{};
  auto place = volume_.list(**directory);
  typename System::entry_info one;
  for (;;) {
    auto looking = volume_.next(place, one);
    const auto found = co_await std::move(looking);
    if (!found) {
      if (found.error() != volume_error::not_found)
        co_return why(found.error());
      if (place.damaged != 0)
        out.is_a_part();
      co_return cause{};
    }
    if (out.size() == at_most) {
      out.is_a_part();
      co_return cause{};
    }
    if (!detail::is_a_name(one.name_view())) {
      out.is_a_part();
      continue;
    }
    bool left_by_keep = false;
    if (by_copies_ != nullptr) {
      task<bool> telling = (this->*by_copies_->is_left_by_keep)(one); // in two steps, as in begin()
      left_by_keep = co_await std::move(telling);
    }
    if (!out.add({.name = one.name_view(),
                  .size = one.is_dir() ? 0 : one.size,
                  .changed = detail::date_of(System::time_of(one)),
                  .is_directory = one.is_dir(),
                  .may_be_deleted = one.may_be_deleted,
                  .left_by_keep = left_by_keep}))
      co_return cause::no_memory();
  }
}

// Whether a cut in keep() left this file: it has the bytes that its name tells of, or nobody can
// read it.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::is_left_by_keep(const typename System::entry_info& one)
    -> task<bool> {
  const std::string_view name = one.name_view();
  if (one.is_dir() || name.size() <= detail::beside_bytes)
    co_return false;
  const auto checksum =
      detail::checksum_beside(name, name.substr(0, name.size() - detail::beside_bytes),
                              [this](char16_t unit) { return volume_.capital(unit); });
  if (!checksum)
    co_return false;
  const auto whole = co_await is_whole(volume_.handle(one), *checksum);
  co_return !whole || *whole;
}

// The directory at `path`, or nothing when there is none.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::open_directory(std::string_view path)
    -> task<step_result<std::optional<typename System::file>>> {
  using found = std::optional<typename System::file>;
  if (path.find_first_not_of('/') == std::string_view::npos)
    co_return found(volume_.root());
  const auto opened = co_await open_file(path);
  if (opened)
    co_return found(*opened);
  if (opened.error() == cause(volume_error::not_found))
    co_return found{};
  co_return std::unexpected(opened.error());
}

template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::count_free() -> task<step_result<std::uint64_t>> {
  // For many sectors a request. Without it they come one by one.
  detail::page_memory large(16 * page_bytes);
  const auto free = co_await volume_.free_bytes(large.bytes());
  if (window_.may_hold_memory())
    large.leak();
  if (!free)
    co_return std::unexpected(why(free.error()));
  co_return *free;
}

// The length of the file at `path`, or nothing when there is none. `out_protected`: whether it is
// marked as one that stays as it is.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::size_of(std::string_view path, bool* out_protected)
    -> task<step_result<std::optional<std::uint64_t>>> {
  const auto found = co_await open_file(path);
  if (!found) {
    if (found.error() == cause(volume_error::not_found))
      co_return std::optional<std::uint64_t>{};
    co_return std::unexpected(found.error());
  }
  if (found->is_dir())
    co_return std::unexpected(cause(volume_error::is_dir));
  if (out_protected != nullptr)
    *out_protected = System::is_protected(*found);
  co_return std::optional<std::uint64_t>(found->size);
}

// Whether that file is there, also as the one beside it that a cut left.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::is_there(std::string_view path) -> task<step_result<bool>> {
  const auto size = co_await size_of(path);
  // A torn write of the file's own entry, or something worse: then its directory cannot be read
  // to the end either.
  const bool damaged = !size && size.error() == cause(volume_error::corrupt);
  if (!size && !damaged) {
    if (size.error() == cause(volume_error::is_dir))
      co_return false;
    co_return std::unexpected(size.error());
  }
  if (size && *size)
    co_return true;
  const auto beside = co_await find_beside(path, damaged ? ~0u : 0u); // ~0: none is that many-th
  if (!beside)
    co_return std::unexpected(beside.error());
  co_return damaged || beside->has_value();
}

// The checksum in the name of the `number`-th file beside `path`, or nothing.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_beside(std::string_view path, unsigned number)
    -> task<step_result<std::optional<std::uint32_t>>> {
  const detail::split_path parts = detail::split(path);
  const auto directory = co_await open_directory(parts.directory);
  if (!directory)
    co_return std::unexpected(directory.error());
  if (!*directory)
    co_return std::optional<std::uint32_t>{};
  auto place = volume_.list(**directory);
  typename System::entry_info entry;
  for (;;) {
    auto looking = volume_.next(place, entry);
    const auto found = co_await std::move(looking);
    if (!found) {
      if (found.error() != volume_error::not_found)
        co_return std::unexpected(why(found.error()));
      if (by_copies_ != nullptr && place.damaged != 0) // it may be in what is lost
        co_return std::unexpected(cause(volume_error::io));
      co_return std::optional<std::uint32_t>{};
    }
    if (entry.is_dir())
      continue;
    const auto checksum = detail::checksum_beside(
        entry.name_view(), parts.name, [this](char16_t unit) { return volume_.capital(unit); });
    if (checksum && number-- == 0)
      co_return checksum;
  }
}

// Whether the bytes of the file that was opened have that checksum. One that is damaged has not.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::is_whole(step_result<typename System::file> file,
                                             std::uint32_t checksum) -> task<step_result<bool>> {
  if (!file)
    co_return std::unexpected(file.error());
  std::uint32_t state = crc32_init;
  for (std::uint64_t at = 0; at < file->size;) {
    auto reading = volume_.read(*file, at, vtr::lease::borrow(work().subspan(name_bytes)));
    const auto got = co_await std::move(reading);
    if (!got.first) {
      if (got.first.error() == volume_error::corrupt)
        co_return false;
      co_return std::unexpected(why(got.first.error()));
    }
    if (*got.first == 0)
      co_return false;
    state = crc32_update(state, got.second.bytes());
    at += *got.first;
  }
  co_return crc32_final(state) == checksum;
}

// The path of a file beside `path`, in this drive's memory, where the next one goes too; empty
// when it is too long.
template <io::block_device D, class System, class Clock>
std::string_view basic_drive<D, System, Clock>::name_beside(std::string_view path,
                                                            std::uint32_t checksum) const noexcept {
  if (path.size() > name_bytes - suffix_bytes)
    return {};
  char* const text = reinterpret_cast<char*>(work().data());
  char* end = std::ranges::copy(path, text).out;
  *end++ = '.';
  for (int shift = 28; shift >= 0; shift -= 4)
    *end++ = "0123456789ABCDEF"[(checksum >> shift) & 0xf];
  end = std::ranges::copy(std::string_view(".new"), end).out;
  return {text, static_cast<std::size_t>(end - text)};
}

} // namespace vtr::drive
