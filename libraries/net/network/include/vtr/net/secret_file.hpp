// A small file with a secret of the program's in it, such as a server's key, as a system's
// network keeps it (net::system_network's `read_secret`, `write_secret` and `lock_secret`): the
// types of those calls. No net::network needs to have them, and a machine without files has not.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vtr/core/failure.hpp>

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

// Why there is none.
enum class secret_file_error : std::uint8_t {
  cannot_read,  // io_failure
  no_file,      // io_failure: something else is there, such as a folder or a pipe
  folder_shut,  // io_failure: nobody can say whether it is there
  cannot_write, // io_failure
};

constexpr error_list<secret_file_error, 4> errors_of(secret_file_error) noexcept {
  using enum secret_file_error;
  return {"network",
          {{cannot_read, "the file with the program's secret is there, and cannot be read: it may "
                         "be somebody else's"},
           {no_file, "what stands where the program's secret should be is not a file"},
           {folder_shut, "this program may not look into the folder of the file with its secret, "
                         "so the file may be there or not"},
           {cannot_write, "the file with the program's secret cannot be written: its directory "
                          "must exist, and allow this program to make files"}}};
}
constexpr errc to_errc(secret_file_error) noexcept { return errc::io_failure; }

} // namespace vtr::net
