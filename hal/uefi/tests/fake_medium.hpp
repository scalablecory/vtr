// A scripted firmware with a FAT medium, for read_file.hpp: the loaded image, its device, the file
// system and its files, as OVMF has them.
//
// Models: names without regard to capitals; `.`; a name opened from a file, which is looked for
// beside that file (as EDK II's FAT driver does); directories, whose reads give entries; the pool.
// Faults: each call may fail; a size that is not the file's; reads that give less than was asked,
// or say that they gave more; no memory.
// Counts what is open and what the pool has given, so that a test sees what was left behind.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <vtr/uefi/read_file.hpp>

namespace fake {

namespace uefi = vtr::uefi;
using uefi::error_bit;
using uefi::status;

inline constexpr status unsupported = error_bit | 3, too_small = error_bit | 5,
                        device_error = error_bit | 7, no_memory = error_bit | 9,
                        not_found = error_bit | 14;

struct entry {
  bool directory = false;
  std::vector<std::byte> bytes;
  std::uint64_t told = 0; // the size that its directory says
};

struct medium {
  std::map<std::u16string, entry> files = {{u"", {.directory = true, .bytes = {}}}}; // by path

  // --- faults -------------------------------------------------------------------------------
  bool image_unknown = false, no_device = false, no_files = false; // of handle_protocol
  status volume = uefi::success, open = uefi::success, info = uefi::success;
  std::uint64_t info_bytes = 0;                // given back for a file's record, if not 0
  int reads_before_failure = 10'000;           // more than any file here takes
  std::uint64_t read_most = ~std::uint64_t{0}; // of one read
  std::uint64_t boast = 0;                     // added to what a read says that it gave
  bool pool_empty = false;
  std::uint64_t pool_most = std::uint64_t{1} << 32; // of one piece

  // --- what a test reads --------------------------------------------------------------------
  int opened = 0, closed = 0;
  std::uint64_t largest_read = 0;
  std::map<void*, std::unique_ptr<std::byte[]>> pool;
  std::uint32_t pool_type = 0;

  void add(const std::u16string& path, std::string_view text) {
    entry& made = files[path];
    const auto bytes = std::as_bytes(std::span(text));
    made.bytes.assign(bytes.begin(), bytes.end());
    made.told = text.size();
  }
  void add_directory(const std::u16string& path) { files[path].directory = true; }

  medium();
  uefi::boot_services boot{};
  uefi::system_table table{};
  void* image() { return &image_handle_; }

  uefi::detail::file_system_protocol system{};
  uefi::detail::loaded_image_protocol loaded{};
  int image_handle_ = 0, device_handle_ = 0;
};
inline medium* now = nullptr; // what the firmware's functions work on: the latest one

// An open file or directory.
struct handle {
  uefi::detail::file_protocol calls; // first, as the firmware's callers have only this
  std::u16string path;
  std::size_t at = 0;
};
inline handle* of(uefi::detail::file_protocol* self) { return reinterpret_cast<handle*>(self); }
inline uefi::detail::file_protocol* make(std::u16string path);

inline std::u16string capitals(std::u16string text) {
  for (char16_t& c : text)
    if (c >= u'a' && c <= u'z')
      c = static_cast<char16_t>(c - u'a' + u'A');
  return text;
}

inline status VTR_EFIAPI open(uefi::detail::file_protocol* self, uefi::detail::file_protocol** out,
                              const char16_t* name, std::uint64_t mode, std::uint64_t) {
  if (now->open != uefi::success)
    return now->open;
  if (mode != 1)
    return unsupported;
  std::u16string from = of(self)->path;
  if (!now->files[from].directory)
    from = from.substr(0, from.find_last_of(u'/') + 1);
  else if (!from.empty())
    from += u'/';
  const std::u16string wanted =
      std::u16string(name) == u"." ? of(self)->path : capitals(from + name);
  for (const auto& [path, file] : now->files)
    if (!path.empty() && capitals(path) == capitals(wanted)) {
      *out = make(path);
      return uefi::success;
    }
  return not_found;
}
inline status VTR_EFIAPI close(uefi::detail::file_protocol* self) {
  ++now->closed;
  delete of(self);
  return uefi::success;
}
inline status VTR_EFIAPI read(uefi::detail::file_protocol* self, std::uint64_t* size,
                              void* buffer) {
  if (now->reads_before_failure == 0)
    return device_error;
  --now->reads_before_failure;
  now->largest_read = std::max(now->largest_read, *size);
  handle& file = *of(self);
  const auto& bytes = now->files[file.path].bytes;
  const std::uint64_t given =
      std::min({*size, now->read_most, std::uint64_t{bytes.size() - file.at}});
  if (given != 0)
    std::memcpy(buffer, bytes.data() + file.at, given);
  file.at += given;
  *size = given + now->boast;
  return uefi::success;
}
inline status VTR_EFIAPI get_info(uefi::detail::file_protocol* self, const uefi::guid* type,
                                  std::uint64_t* size, void* buffer) {
  if (now->info != uefi::success)
    return now->info;
  if (!(*type == uefi::detail::file_info_guid))
    return unsupported;
  const handle& file = *of(self);
  const std::u16string name = file.path.substr(file.path.find_last_of(u'/') + 1);
  const std::uint64_t need = sizeof(uefi::detail::file_info) + (name.size() + 1) * 2;
  if (*size < need) {
    *size = need;
    return too_small;
  }
  uefi::detail::file_info info{};
  info.info_size = need;
  info.file_size = now->files[file.path].told;
  info.attributes = now->files[file.path].directory ? 0x10 : 0x20;
  std::memcpy(buffer, &info, sizeof info);
  std::memcpy(static_cast<std::byte*>(buffer) + sizeof info, name.c_str(), (name.size() + 1) * 2);
  *size = now->info_bytes != 0 ? now->info_bytes : need;
  return uefi::success;
}
inline uefi::detail::file_protocol* make(std::u16string path) {
  ++now->opened;
  auto* const made = new handle{.calls = {}, .path = std::move(path)};
  made->calls.open = &open;
  made->calls.close = &close;
  made->calls.read = &read;
  made->calls.get_info = &get_info;
  return &made->calls;
}

inline status VTR_EFIAPI open_volume(uefi::detail::file_system_protocol*,
                                     uefi::detail::file_protocol** out) {
  if (now->volume != uefi::success)
    return now->volume;
  *out = make(u"");
  return uefi::success;
}
inline status VTR_EFIAPI handle_protocol(void* of_what, const uefi::guid* protocol, void** out) {
  // A refusal gives an address all the same: only the status says that it is worth nothing.
  if (*protocol == uefi::detail::loaded_image_guid) {
    *out = &now->loaded;
    return of_what == now->image() && !now->image_unknown ? uefi::success : unsupported;
  }
  if (*protocol == uefi::detail::file_system_guid) {
    *out = &now->system;
    return of_what == &now->device_handle_ && !now->no_files ? uefi::success : unsupported;
  }
  return unsupported;
}
inline status VTR_EFIAPI allocate_pool(std::uint32_t type, std::uint64_t size, void** out) {
  if (now->pool_empty || size > now->pool_most)
    return no_memory;
  std::unique_ptr<std::byte[]> made(new std::byte[size]);
  *out = made.get();
  now->pool_type = type;
  now->pool[*out] = std::move(made);
  return uefi::success;
}
inline status VTR_EFIAPI free_pool(void* p) {
  return now->pool.erase(p) == 1 ? uefi::success : error_bit | 2;
}

inline medium::medium() {
  now = this;
  boot.fn[uefi::boot_services::handle_protocol_i] = reinterpret_cast<void*>(&handle_protocol);
  boot.fn[uefi::boot_services::allocate_pool_i] = reinterpret_cast<void*>(&allocate_pool);
  boot.fn[uefi::boot_services::free_pool_i] = reinterpret_cast<void*>(&free_pool);
  table.boot = &boot;
  system.open_volume = &open_volume;
  loaded.device = &device_handle_;
}

} // namespace fake
