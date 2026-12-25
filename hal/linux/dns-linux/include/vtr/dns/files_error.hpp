// What keeps a system_resolver from being made, or from reading this system's files again:
// the detail of the vtr failure that it throws.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::dns {

// Which of its files a system_resolver could not have, or what else.
enum class files_error : std::uint8_t {
  servers_unreadable, // /etc/resolv.conf is there, and the system does not give it out
  hosts_unreadable,   // the same of /etc/hosts
  too_large,          // one of the two is over system_resolver::max_file
  no_chance,          // the source of chance gave nothing
};

[[nodiscard]] constexpr const char* describe(files_error why) noexcept {
  switch (why) {
  case files_error::servers_unreadable:
    return "the file with this system's name servers cannot be read";
  case files_error::hosts_unreadable:
    return "this system's hosts file cannot be read";
  case files_error::too_large:
    return "the file of name servers or of hosts is too long";
  case files_error::no_chance:
    return "no random numbers for a resolver";
  }
  return "unknown error";
}

inline constexpr error_domain files_error_domain{
    "dns files",
    [](std::uint16_t detail) noexcept { return describe(static_cast<files_error>(detail)); }};
constexpr const error_domain& domain_of(files_error) noexcept { return files_error_domain; }

// too_large is thrown as out_of_space, the others as io_failure.
constexpr errc to_errc(files_error why) noexcept {
  return why == files_error::too_large ? errc::no_space : errc::io_failure;
}

} // namespace vtr::dns
