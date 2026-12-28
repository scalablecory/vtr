// Where a symbolic link leads, from what Windows keeps of it: REPARSE_DATA_BUFFER, which only the
// headers for drivers have. Names no call of Windows, so that a test can give it any bytes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace vtr::secrets {

// The path behind the link, in a form that the calls of Windows take. `folder` is the one that the
// link is in, with what parts them at its end; `disk` that folder's disk, as in "C:". Nothing for
// bytes that are no symbolic link.
//
// The bytes are a tag of 4, a size of 2 and 2 unused; then the place and the size of the target's
// name and of the name for people, in bytes, 2 each; 4 of flags, of which the lowest says that the
// name begins in the link's folder; and the names.
inline std::optional<std::wstring> link_target(std::span<const std::byte> bytes,
                                               std::wstring_view folder, std::wstring_view disk) {
  constexpr std::uint32_t symbolic_link = 0xA000'000C;
  constexpr std::size_t names_at = 20;
  std::uint32_t tag = 0, flags = 0;
  std::uint16_t at = 0, size = 0;
  if (bytes.size() < names_at)
    return std::nullopt;
  std::memcpy(&tag, bytes.data(), sizeof tag);
  std::memcpy(&at, bytes.data() + 8, sizeof at);
  std::memcpy(&size, bytes.data() + 10, sizeof size);
  std::memcpy(&flags, bytes.data() + 16, sizeof flags);
  const auto names = bytes.subspan(names_at);
  if (tag != symbolic_link || size == 0 || size % 2 != 0 || std::size_t{at} + size > names.size())
    return std::nullopt;
  std::wstring to(size / 2, L'\0');
  std::memcpy(to.data(), names.data() + at, size);
  if ((flags & 1) != 0) {
    if (to.starts_with(L'\\')) // from the top of the link's disk
      return std::wstring(disk) + to;
    return std::wstring(folder) + to;
  }
  // A whole name is one of the kernel's: \??\C:\a, \??\UNC\server\share\a, \??\Volume{...}\a.
  constexpr std::wstring_view kernels = L"\\??\\", network = L"UNC\\";
  if (!to.starts_with(kernels))
    return std::nullopt;
  to.erase(0, kernels.size());
  if (to.starts_with(network))
    return L"\\\\" + to.substr(network.size());
  return to.size() > 1 && to[1] == L':' ? to : L"\\\\?\\" + to;
}

} // namespace vtr::secrets
