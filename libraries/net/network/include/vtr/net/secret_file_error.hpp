// Why a system's network gives no file with a secret (secret_file.hpp). In a file of its own,
// without std::string, for code that is compiled for a machine without files too.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::net {

// What stopped the reading or writing of the file.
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
