// The bodies of what a program asks a partition that it was given: its name as text, its type's
// name, the disk that it is, and which one of a table has a name. Their contracts are in
// `../partition.hpp`, which includes this file at its end.
#pragma once

#include <string_view>
#include <vtr/block/slice.hpp>
#include <vtr/partition/partition.hpp> // IWYU pragma: keep

namespace vtr::partition {

namespace detail {

inline constexpr char32_t no_character = 0xffffffff;

// Takes one character off the front of `text`, which is not empty; no_character when it is none
// (overlong, cut off, a surrogate, over 10FFFFh).
constexpr char32_t take_utf8(std::string_view& text) noexcept {
  const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(text[at]); };
  const unsigned lead = byte(0);
  const std::size_t size = lead < 0x80           ? 1
                           : (lead >> 5) == 0x6  ? 2
                           : (lead >> 4) == 0xe  ? 3
                           : (lead >> 3) == 0x1e ? 4
                                                 : 0;
  if (size == 0 || size > text.size())
    return no_character;
  char32_t out = size == 1 ? lead : lead & (0x7fu >> size);
  for (std::size_t at = 1; at < size; ++at) {
    if ((byte(at) >> 6) != 2)
      return no_character;
    out = (out << 6) | (byte(at) & 0x3f);
  }
  constexpr char32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
  if (out < least[size] || (out >= 0xd800 && out < 0xe000) || out > 0x10ffff)
    return no_character;
  text.remove_prefix(size);
  return out;
}

constexpr bool is_control(char32_t one) noexcept {
  return one < 0x20 || (one >= 0x7f && one < 0xa0);
}

// `name` as a table keeps it, zeros behind it. False for a name that a table cannot have: empty,
// longer than 36 units, no UTF-8, or with a control character in it.
constexpr bool to_table_name(std::string_view name, std::array<char16_t, 36>& out) noexcept {
  out = {};
  if (name.empty())
    return false;
  for (std::size_t at = 0; !name.empty();) {
    const char32_t one = take_utf8(name);
    if (one == no_character || is_control(one) || at + (one > 0xffff ? 2 : 1) > out.size())
      return false;
    if (one > 0xffff) {
      out[at++] = static_cast<char16_t>(0xd7c0 + (one >> 10));
      out[at++] = static_cast<char16_t>(0xdc00 + (one & 0x3ff));
    } else {
      out[at++] = static_cast<char16_t>(one);
    }
  }
  return true;
}

// Whether both name the same. What stands behind a name's end is no part of it.
constexpr bool same_name(const std::array<char16_t, 36>& one,
                         const std::array<char16_t, 36>& other) noexcept {
  for (std::size_t at = 0; at < one.size(); ++at) {
    if (one[at] != other[at])
      return false;
    if (one[at] == 0)
      break;
  }
  return true;
}

struct type_with_name {
  guid type;
  const char* name;
};
inline constexpr type_with_name named_types[] = {
    {type_guid::program_data, "a program's data"},
    {type_guid::efi_system, "EFI system"},
    {type_guid::basic_data, "Windows or shared data"},
    {type_guid::linux_data, "Linux data"},
    {guid::parse("E3C9E316-0B5C-4DB8-817D-F92DF00215AE"), "Microsoft reserved"},
    {guid::parse("DE94BBA4-06D1-4D40-A16A-BFD50179D6AC"), "Windows recovery"},
    {guid::parse("0657FD6D-A4AB-43C4-84E5-0933C84B4F4F"), "Linux swap"},
    {guid::parse("E6D6D379-F507-44C2-A23C-238F2A3DF928"), "Linux LVM"},
    {guid::parse("A19D880F-05FC-4D3B-A006-743F0F84911E"), "Linux RAID"},
    {guid::parse("4F68BCE3-E8CD-4DB1-96E7-FBCAF984B709"), "Linux system"},
    {guid::parse("BC13C2FF-59E6-4262-A352-B275FD6F7172"), "Linux boot"},
    {guid::parse("21686148-6449-6E6F-744E-656564454649"), "BIOS boot"},
    {guid::parse("48465300-0000-11AA-AA11-00306543ECAC"), "Apple HFS+"},
    {guid::parse("7C3457EF-0000-11AA-AA11-00306543ECAC"), "Apple APFS"},
};

constexpr const char* name_of_mbr_type(std::uint8_t type) noexcept {
  switch (type) {
  case 0x01:
  case 0x04:
  case 0x06:
  case 0x0b:
  case 0x0c:
  case 0x0e:
    return "FAT";
  case 0x07:
    return "NTFS or exFAT";
  case 0x82:
    return "Linux swap";
  case 0x83:
    return "Linux data";
  case 0x8e:
    return "Linux LVM";
  case 0xef:
    return "EFI system";
  case 0xfd:
    return "Linux RAID";
  default:
    return "unknown";
  }
}

} // namespace detail

constexpr small_text partition_info::name_text() const noexcept {
  small_text out;
  for (std::size_t at = 0; at < name.size() && name[at] != 0; ++at) {
    char32_t one = name[at];
    if (one >= 0xd800 && one < 0xe000) {
      const bool is_pair =
          one < 0xdc00 && at + 1 < name.size() && name[at + 1] >= 0xdc00 && name[at + 1] < 0xe000;
      one = is_pair ? 0x10000 + ((one - 0xd800) << 10) + (name[++at] - 0xdc00u) : 0xfffd;
    }
    out.append(detail::is_control(one) ? 0xfffd : one);
  }
  return out;
}

constexpr const char* partition_info::type_name() const noexcept {
  if (type.is_zero())
    return detail::name_of_mbr_type(mbr_type);
  for (const detail::type_with_name& known : detail::named_types)
    if (known.type == type)
      return known.name;
  return "unknown";
}

template <io::block_device D>
block::slice<D> partition_info::on(D& disk) const {
  return block::slice_of(disk, first, count);
}

template <std::size_t MaxPartitions>
constexpr std::optional<partition_info>
table<MaxPartitions>::find(std::string_view name) const noexcept {
  std::array<char16_t, 36> wanted{};
  if (detail::to_table_name(name, wanted))
    for (const partition_info& part : partitions())
      if (detail::same_name(part.name, wanted))
        return part;
  return std::nullopt;
}

} // namespace vtr::partition
