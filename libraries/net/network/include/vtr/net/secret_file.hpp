// A small file with a secret of the program's in it, such as a server's key, as a system's
// network keeps it (net::system_network's `read_secret`, `write_secret` and `lock_secret`): the
// types of those calls. No net::network needs to have them, and a machine without files has not.
#pragma once

#include <cstddef>
#include <string>
#include <vtr/net/secret_file_error.hpp> // IWYU pragma: export

namespace vtr::net {

// What `read_secret` found.
struct secret_file {
  std::size_t size; // bytes read; as many as there was room for means that there may be more
  // Whether other people on this machine can, than the program's user and the administrator.
  bool others_can_read;
  bool others_can_write; // and so put a secret of theirs there
  // What a person does about either, one or more whole lines. Empty where it is `chmod 600`, and
  // when neither is so.
  std::string mend = {};
};

} // namespace vtr::net
