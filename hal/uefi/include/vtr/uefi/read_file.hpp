// Files of the medium that the program was started from, a stick for example, read through the
// firmware (decision 0265; UEFI 2.10 9.1, 13.4 and 13.5). Until take_computer():
//
//   if (const auto greeting = uefi::read_file(*firmware, image, u"greeting.txt"))
//     screen.write(greeting->text());
//   else
//     screen.write(describe(greeting.error()));
//
// The medium is not trusted: a file counts as read when as much has come as the medium said that
// it has, and no more. What is in the file is for the caller to doubt.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/uefi/uefi.hpp>

namespace vtr::uefi {

// Why there is no file.
enum class file_error : std::uint8_t {
  no_medium = 1, // started from what has no files, over the network for example
  no_file,
  directory,
  too_large, // for the caller's array
  no_memory,
  wrong_size, // it ended before the size that the medium told, or went on after it
  unreadable, // the medium, or the firmware's driver for it, failed
};

inline const char* describe(file_error error) noexcept {
  switch (error) {
  case file_error::no_medium:
    return "the program was not started from a medium with files";
  case file_error::no_file:
    return "there is no file of this name on the medium";
  case file_error::directory:
    return "this name is a directory's";
  case file_error::too_large:
    return "the file does not fit into the array";
  case file_error::no_memory:
    return "the firmware has no memory for the file";
  case file_error::wrong_size:
    return "the file is not as long as its directory says";
  case file_error::unreadable:
    return "the medium could not be read";
  }
  return "unknown error";
}

// What was in a file.
struct file_contents {
  std::span<std::byte> bytes;
  [[nodiscard]] std::string_view text() const noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
  }
};

namespace detail {

// EFI_FILE_PROTOCOL (13.5), the members used here.
struct file_protocol {
  std::uint64_t revision;
  status(VTR_EFIAPI* open)(file_protocol* self, file_protocol** out, const char16_t* name,
                           std::uint64_t mode, std::uint64_t attributes);
  status(VTR_EFIAPI* close)(file_protocol* self);
  void* delete_file;
  status(VTR_EFIAPI* read)(file_protocol* self, std::uint64_t* size, void* buffer);
  void* write;
  void* get_position;
  void* set_position;
  status(VTR_EFIAPI* get_info)(file_protocol* self, const guid* type, std::uint64_t* size,
                               void* buffer);
};
inline constexpr std::uint64_t read_mode = 1, directory_attribute = 0x10;

// EFI_SIMPLE_FILE_SYSTEM_PROTOCOL (13.4).
struct file_system_protocol {
  std::uint64_t revision;
  status(VTR_EFIAPI* open_volume)(file_system_protocol* self, file_protocol** out_root);
};
inline constexpr guid file_system_guid = {
    0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};

// EFI_LOADED_IMAGE_PROTOCOL (9.1), up to the member used here.
struct loaded_image_protocol {
  std::uint32_t revision;
  void* parent;
  system_table* firmware;
  void* device; // what the image was loaded from
};
inline constexpr guid loaded_image_guid = {
    0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};

// EFI_FILE_INFO (13.5.16), before the name.
struct file_info {
  std::uint64_t info_size, file_size, physical_size;
  std::uint64_t created[2], accessed[2], modified[2]; // three EFI_TIMEs of 16 bytes
  std::uint64_t attributes;
};
static_assert(sizeof(file_info) == 80);
inline constexpr guid file_info_guid = {
    0x09576e92, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
// The longest name in a FAT directory, without its end.
inline constexpr std::size_t name_max = 255;

inline constexpr status out_of_resources = error_bit | 9, not_found = error_bit | 14;
inline file_error why(status failed, file_error otherwise = file_error::unreadable) noexcept {
  return failed == not_found          ? file_error::no_file
         : failed == out_of_resources ? file_error::no_memory
                                      : otherwise;
}

// An open file or directory; closed with the object.
class open_file {
public:
  open_file() = default;
  open_file(const open_file&) = delete;
  open_file& operator=(const open_file&) = delete;
  ~open_file() { reset(nullptr); }

  file_protocol* operator->() const noexcept { return at_; }
  file_protocol* get() const noexcept { return at_; }
  void reset(file_protocol* next) noexcept {
    if (at_ != nullptr)
      (void)at_->close(at_);
    at_ = next;
  }

private:
  file_protocol* at_ = nullptr;
};

// Opens the root of the medium that `image` was loaded from.
inline std::expected<void, file_error> open_root(system_table& firmware, void* image,
                                                 open_file& out) noexcept {
  void* found = nullptr;
  if (firmware.boot->handle_protocol(image, &loaded_image_guid, &found) != success ||
      found == nullptr)
    return std::unexpected(file_error::no_medium);
  void* const device = static_cast<loaded_image_protocol*>(found)->device;
  found = nullptr;
  // A `device` of null, that of a program that came from no device, is refused there.
  if (firmware.boot->handle_protocol(device, &file_system_guid, &found) != success ||
      found == nullptr)
    return std::unexpected(file_error::no_medium);
  auto* const files = static_cast<file_system_protocol*>(found);
  file_protocol* root = nullptr;
  if (const status s = files->open_volume(files, &root); s != success || root == nullptr)
    return std::unexpected(s == success ? file_error::unreadable : why(s));
  out.reset(root);
  return {};
}

inline std::expected<file_info, file_error> info_of(const open_file& file) noexcept {
  alignas(8) std::byte room[sizeof(file_info) + (name_max + 1) * sizeof(char16_t)];
  std::uint64_t size = sizeof room;
  if (const status s = file->get_info(file.get(), &file_info_guid, &size, room); s != success)
    return std::unexpected(why(s));
  if (size < sizeof(file_info))
    return std::unexpected(file_error::unreadable);
  file_info info;
  __builtin_memcpy(&info, room, sizeof info);
  return info;
}

// Opens `path`, a name at a time, as firmware differs in what it makes of a `/`, and a name of
// `path` has no end that the firmware understands.
inline std::expected<file_info, file_error>
open_path(system_table& firmware, void* image, std::u16string_view path, open_file& out) noexcept {
  if (const auto root = open_root(firmware, image, out); !root)
    return std::unexpected(root.error());
  auto info = info_of(out);
  while (info && !path.empty()) {
    const std::size_t length = path.find_first_of(u"/\\");
    const std::u16string_view name = path.substr(0, length);
    path.remove_prefix(length == path.npos ? path.size() : length + 1);
    if (name.empty())
      continue;
    if ((info->attributes & directory_attribute) == 0 || name.size() > name_max)
      return std::unexpected(file_error::no_file);
    char16_t ended[name_max + 1] = {};
    for (std::size_t i = 0; i < name.size(); ++i)
      ended[i] = name[i];
    file_protocol* next = nullptr;
    if (const status s = out->open(out.get(), &next, ended, read_mode, 0);
        s != success || next == nullptr)
      return std::unexpected(s == success ? file_error::unreadable : why(s));
    out.reset(next);
    info = info_of(out);
  }
  if (info && (info->attributes & directory_attribute) != 0)
    return std::unexpected(file_error::directory);
  return info;
}

// Fills `to` with the whole file, which has to end there.
inline std::expected<void, file_error> read_whole(const open_file& file,
                                                  std::span<std::byte> to) noexcept {
  // Some firmware fails at a file read in one go; Linux's EFI stub reads a mebibyte at a time.
  constexpr std::uint64_t read_max = 1 << 20;
  std::byte beyond;
  for (;;) {
    const std::uint64_t asked = to.empty() ? 1 : to.size() < read_max ? to.size() : read_max;
    std::uint64_t got = asked;
    if (file->read(file.get(), &got, to.empty() ? &beyond : to.data()) != success || got > asked)
      return std::unexpected(file_error::unreadable);
    if (to.empty() != (got == 0)) // it goes on, or has ended too early
      return std::unexpected(file_error::wrong_size);
    if (got == 0)
      return {};
    to = to.subspan(got);
  }
}

} // namespace detail

// The whole of a file of the medium that the program was started from, in the caller's array. No
// memory is taken. `path` starts at the medium's root, with `/` or the firmware's `\` between its
// names; whether capitals matter is the medium's to say (on FAT they do not).
// What is in the array after an error means nothing.
[[nodiscard]] inline std::expected<file_contents, file_error>
read_file(system_table& firmware, void* image, std::u16string_view path,
          std::span<std::byte> into) noexcept {
  detail::open_file file;
  const auto info = detail::open_path(firmware, image, path, file);
  if (!info)
    return std::unexpected(info.error());
  if (info->file_size > into.size())
    return std::unexpected(file_error::too_large);
  into = into.first(static_cast<std::size_t>(info->file_size));
  if (const auto read = detail::read_whole(file, into); !read)
    return std::unexpected(read.error());
  return file_contents{into};
}

// The same in memory of the firmware's, as much as the file needs. It is loader_data, which stays
// the program's after take_computer(), so nobody has to give it back; free_pool() does until then.
[[nodiscard]] inline std::expected<file_contents, file_error>
read_file(system_table& firmware, void* image, std::u16string_view path) noexcept {
  detail::open_file file;
  const auto info = detail::open_path(firmware, image, path, file);
  if (!info)
    return std::unexpected(info.error());
  void* memory = nullptr;
  if (info->file_size != 0 &&
      (firmware.boot->allocate_pool(loader_data, info->file_size, &memory) != success ||
       memory == nullptr))
    return std::unexpected(file_error::no_memory);
  const std::span<std::byte> into(static_cast<std::byte*>(memory),
                                  static_cast<std::size_t>(info->file_size));
  if (const auto read = detail::read_whole(file, into); !read) {
    if (memory != nullptr)
      (void)firmware.boot->free_pool(memory);
    return std::unexpected(read.error());
  }
  return file_contents{into};
}

} // namespace vtr::uefi
