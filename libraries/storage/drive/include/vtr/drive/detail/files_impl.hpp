// A drive's calls on files. The declarations and contracts are in `../drive.hpp`, which
// includes this file at its end.
//
// How keep() replaces a file (decision 0245 items 14 to 17). The new bytes go whole into a file
// beside the old one, whose name has their CRC-32. Then the old one is removed, and then the new
// one gets its name; each step is safe before the next. So whatever a cut leaves is read by one
// rule: **the file at the path when it has bytes, else the one beside it when its bytes have the
// checksum of its name.** That is also right after a rename that was broken off and repaired,
// which may leave either name with the file and the other one empty. exFAT adds a case
// (System::may_hide_files): a cut can tear the entry of the file at the path, which is `corrupt`
// until a repair. load() then takes the one beside it, if that is whole, and else says corrupt.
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
#include <vtr/drive/drive.hpp>

namespace vtr::drive {

namespace detail {

constexpr char lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
constexpr bool same_text(std::string_view a, std::string_view b) noexcept {
  return std::ranges::equal(a, b, {}, lower, lower);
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
constexpr std::optional<std::uint32_t> checksum_beside(std::string_view found,
                                                       std::string_view name) noexcept {
  constexpr std::string_view end = ".new";
  if (found.size() != name.size() + 1 + 8 + end.size() ||
      !same_text(found.substr(0, name.size()), name) || found[name.size()] != '.' ||
      !same_text(found.substr(name.size() + 9), end))
    return std::nullopt;
  const auto checksum = charconv::hex_to_integer<std::uint32_t>(found.substr(name.size() + 1, 8));
  if (!checksum)
    return std::nullopt;
  return *checksum;
}

} // namespace detail

// --- the public calls ---

template <io::block_device D, class System>
task<void> basic_drive<D, System>::append(std::string_view path, std::span<const std::byte> bytes) {
  call now(*this);
  cause failed = co_await begin(now, false);
  if (!failed)
    failed = co_await append_to(path, bytes);
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System>
task<void> basic_drive<D, System>::keep(std::string_view path, std::span<const std::byte> bytes) {
  call now(*this);
  cause failed = co_await begin(now, false);
  if (!failed)
    failed = co_await keep_as(path, bytes);
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
}

template <io::block_device D, class System>
task<std::optional<std::span<std::byte>>>
basic_drive<D, System>::load(std::string_view path, std::span<std::byte> memory) {
  call now(*this);
  std::optional<std::size_t> size;
  cause failed = co_await begin(now, true);
  if (!failed) {
    const auto loaded = co_await load_from(path, memory);
    if (loaded)
      size = *loaded;
    else
      failed = loaded.error();
  }
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
  if (!size)
    co_return std::nullopt;
  co_return memory.first(*size);
}

template <io::block_device D, class System>
task<std::optional<std::string_view>> basic_drive<D, System>::load(std::string_view path,
                                                                   std::span<char> memory) {
  const auto bytes = co_await load(path, std::as_writable_bytes(memory));
  if (!bytes)
    co_return std::nullopt;
  co_return std::string_view(memory.data(), bytes->size());
}

template <io::block_device D, class System>
task<bool> basic_drive<D, System>::holds(std::string_view path) {
  call now(*this);
  bool there = false;
  cause failed = co_await begin(now, true);
  if (!failed) {
    const auto found = co_await is_there(path);
    if (found)
      there = *found;
    else
      failed = found.error();
  }
  if (says_other_contents(failed))
    failed = cause{};
  failed = co_await end(now, failed);
  if (failed)
    detail::raise_cause(failed);
  co_return there;
}

// --- writing ---

// Makes what the program wrote through volume() safe, so that a failure after it is of the
// call's own bytes.
template <io::block_device D, class System>
auto basic_drive<D, System>::sync_first() -> task<cause> {
  for (int left = tries;;) {
    const auto synced = co_await volume_.sync();
    if (synced)
      co_return cause{};
    const cause failed = why(synced.error());
    if (failed != cause(volume_error::io) || --left == 0)
      co_return failed;
  }
}

template <io::block_device D, class System>
auto basic_drive<D, System>::write(typename System::file& file, std::uint64_t at,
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

template <io::block_device D, class System>
auto basic_drive<D, System>::append_to(std::string_view path, std::span<const std::byte> bytes)
    -> task<cause> {
  if (volume_.read_only())
    co_return volume_error::read_only; // and settle(), which mounts for writing, has no reason
  cause failed = co_await sync_first();
  if (failed)
    co_return failed;
  broken_off_ = true; // until end()
  std::optional<std::uint64_t> old_size;
  for (int left = tries;;) {
    failed = co_await append_once(path, bytes, old_size);
    if (!may_try_again(failed) || --left == 0)
      co_return failed;
    failed = co_await mount_again();
    if (failed)
      co_return failed;
  }
}

// `old_size`: the file's length when the call began, once it is known.
template <io::block_device D, class System>
auto basic_drive<D, System>::append_once(std::string_view path, std::span<const std::byte> bytes,
                                         std::optional<std::uint64_t>& old_size) -> task<cause> {
  step_result<typename System::file> file;
  // A keep() that was cut off may have left the file's bytes beside it: an empty file takes
  // them. And one that load() could take for this file, when a cut in this call hides it, goes.
  bool tidied = false;
  for (bool now = System::may_hide_files;; now = true) {
    if (now) {
      bool there = false;
      const cause failed = co_await tidy(path, there);
      if (failed)
        co_return failed;
      tidied = true;
    }
    file = co_await open_or_make(path);
    if (!file)
      co_return file.error();
    if (file->is_dir())
      co_return volume_error::is_dir;
    if (file->size != 0 || old_size || tidied)
      break;
  }
  if (!old_size)
    old_size = file->size;
  if (file->size < *old_size)
    co_return error::changed;
  if (file->size > *old_size) { // a part of an earlier try
    const auto cut = co_await volume_.truncate(*file, *old_size);
    if (!cut)
      co_return why(cut.error());
  }
  const cause failed = co_await write(*file, *old_size, bytes);
  if (failed)
    co_return failed;
  const auto synced = co_await volume_.sync();
  co_return synced ? cause{} : why(synced.error());
}

template <io::block_device D, class System>
auto basic_drive<D, System>::keep_as(std::string_view path, std::span<const std::byte> bytes)
    -> task<cause> {
  if (volume_.read_only())
    co_return volume_error::read_only; // as in append_to()
  cause failed = co_await sync_first();
  if (failed)
    co_return failed;
  broken_off_ = true; // until end()
  const std::uint32_t checksum = crc32(bytes);
  for (int left = tries;;) {
    failed = co_await replace(path, bytes, checksum);
    if (!may_try_again(failed) || --left == 0)
      co_return failed;
    failed = co_await mount_again();
    if (failed)
      co_return failed;
  }
}

template <io::block_device D, class System>
auto basic_drive<D, System>::replace(std::string_view path, std::span<const std::byte> bytes,
                                     std::uint32_t checksum) -> task<cause> {
  bool there = false; // a file at the path
  cause failed = co_await tidy(path, there);
  if (failed)
    co_return failed;
  const std::string_view beside = name_beside(path, checksum);
  if (beside.empty())
    co_return volume_error::invalid_name;
  {
    auto file = co_await open_or_make(beside, {.truncate = true});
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
  co_return failed;
}

// Ends what a cut left of an earlier keep(): with bytes at the path a file beside it is of no
// use; without, a whole one beside it is the file, and gets its name.
template <io::block_device D, class System>
auto basic_drive<D, System>::tidy(std::string_view path, bool& there) -> task<cause> {
  for (unsigned number = 0;; ++number) {
    const auto size = co_await size_of(path);
    if (!size)
      co_return size.error();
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
      const auto whole = co_await is_whole(beside, **found);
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

template <io::block_device D, class System>
auto basic_drive<D, System>::open_file(std::string_view path, typename System::open_mode how)
    -> task<step_result<typename System::file>> {
  const auto opened = co_await volume_.open(path, how);
  if (!opened)
    co_return std::unexpected(why(opened.error()));
  co_return *opened;
}

template <io::block_device D, class System>
auto basic_drive<D, System>::make_file(std::string_view path) -> task<cause> {
  const auto made = co_await volume_.create(path);
  co_return made ? cause{} : why(made.error());
}

// Opens the file, and makes it when it is not there. FAT makes one with create(), so that a power
// cut leaves none under a short name. An exFAT file has only one name.
template <io::block_device D, class System>
auto basic_drive<D, System>::open_or_make(std::string_view path, typename System::open_mode how)
    -> task<step_result<typename System::file>> {
  constexpr bool has_create = requires { volume_.create(path); };
  how.create = !has_create;
  for (bool made = !has_create;; made = true) {
    auto file = co_await open_file(path, how);
    if (made || file || file.error() != cause(volume_error::not_found))
      co_return file;
    if constexpr (has_create)
      if (const cause failed = co_await make_file(path))
        co_return std::unexpected(failed);
  }
}

template <io::block_device D, class System>
auto basic_drive<D, System>::remove_file(std::string_view path) -> task<cause> {
  const auto removed = co_await volume_.remove(path);
  co_return removed ? cause{} : why(removed.error());
}

template <io::block_device D, class System>
auto basic_drive<D, System>::rename_file(std::string_view from, std::string_view to)
    -> task<cause> {
  const auto renamed = co_await volume_.rename(from, to);
  co_return renamed ? cause{} : why(renamed.error());
}

// --- reading ---

template <io::block_device D, class System>
auto basic_drive<D, System>::load_from(std::string_view path, std::span<std::byte> memory)
    -> task<step_result<std::optional<std::size_t>>> {
  const auto size = co_await size_of(path);
  // Its entry may be the one that a cut in keep() tore, after the bytes beside it were whole.
  const bool damaged = !size && size.error() == cause(volume_error::corrupt);
  if (!size && !damaged)
    co_return std::unexpected(size.error());
  std::string_view from = path;
  if (damaged || size->value_or(0) == 0) {
    bool longer = false; // one beside it has no room in `memory`
    for (unsigned number = 0;; ++number) {
      const auto found = co_await find_beside(path, number);
      if (!found)
        co_return std::unexpected(found.error());
      if (!*found) {
        if (longer)
          co_return std::unexpected(cause(error::too_long));
        if (damaged)
          co_return std::unexpected(size.error());
        if (!*size)
          co_return std::optional<std::size_t>{};
        co_return std::optional<std::size_t>(0); // an empty file is one
      }
      if (number == most_beside)
        co_return std::unexpected(cause(volume_error::corrupt));
      from = name_beside(path, **found);
      if (from.empty())
        continue;
      // Not read for its checksum: `memory` is the limit on what a stranger's file may cost.
      const auto length = co_await size_of(from);
      if (!length)
        co_return std::unexpected(length.error());
      if (length->value_or(0) > memory.size()) {
        longer = true;
        continue;
      }
      const auto whole = co_await is_whole(from, **found);
      if (!whole)
        co_return std::unexpected(whole.error());
      if (*whole)
        break;
    }
  }
  auto file = co_await open_file(from, {.write = false});
  if (!file)
    co_return std::unexpected(file.error());
  if (file->size > memory.size())
    co_return std::unexpected(cause(error::too_long));
  const auto length = static_cast<std::size_t>(file->size);
  for (std::size_t at = 0; at < length;) {
    const std::size_t rest = std::min<std::size_t>(length - at, most_at_once);
    auto reading = volume_.read(*file, at, vtr::lease::borrow(memory.subspan(at, rest)));
    const auto got = co_await std::move(reading);
    if (!got.first)
      co_return std::unexpected(why(got.first.error()));
    if (*got.first == 0)
      co_return std::unexpected(cause(volume_error::corrupt));
    at += *got.first;
  }
  co_return std::optional<std::size_t>(length);
}

// The length of the file at `path`, or nothing when there is none.
template <io::block_device D, class System>
auto basic_drive<D, System>::size_of(std::string_view path)
    -> task<step_result<std::optional<std::uint64_t>>> {
  const auto found = co_await volume_.stat(path);
  if (!found) {
    if (found.error() == volume_error::not_found)
      co_return std::optional<std::uint64_t>{};
    co_return std::unexpected(why(found.error()));
  }
  if (found->is_dir())
    co_return std::unexpected(cause(volume_error::is_dir));
  co_return std::optional<std::uint64_t>(found->size);
}

// Whether that file is there, also as the one beside it that a cut left.
template <io::block_device D, class System>
auto basic_drive<D, System>::is_there(std::string_view path) -> task<step_result<bool>> {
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
template <io::block_device D, class System>
auto basic_drive<D, System>::find_beside(std::string_view path, unsigned number)
    -> task<step_result<std::optional<std::uint32_t>>> {
  const detail::split_path parts = detail::split(path);
  typename System::file directory = volume_.root();
  if (parts.directory.find_first_not_of('/') != std::string_view::npos) {
    const auto opened = co_await open_file(parts.directory, {.write = false});
    if (!opened) {
      if (opened.error() == cause(volume_error::not_found))
        co_return std::optional<std::uint32_t>{};
      co_return std::unexpected(opened.error());
    }
    directory = *opened;
  }
  auto place = volume_.list(directory);
  for (;;) {
    auto listing = volume_.next(place);
    const auto entry = co_await std::move(listing);
    if (!entry) {
      if (entry.error() == volume_error::not_found)
        co_return std::optional<std::uint32_t>{};
      co_return std::unexpected(why(entry.error()));
    }
    if (entry->is_dir())
      continue;
    const auto checksum = detail::checksum_beside(entry->name_view(), parts.name);
    if (checksum && number-- == 0)
      co_return checksum;
  }
}

// Whether the file's bytes have that checksum. A file that is damaged has not.
template <io::block_device D, class System>
auto basic_drive<D, System>::is_whole(std::string_view beside, std::uint32_t checksum)
    -> task<step_result<bool>> {
  auto file = co_await open_file(beside, {.write = false});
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
template <io::block_device D, class System>
std::string_view basic_drive<D, System>::name_beside(std::string_view path,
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
