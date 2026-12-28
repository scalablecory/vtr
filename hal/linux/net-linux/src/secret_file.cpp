// The file that a system_network keeps a secret in: secrets' calls, with this network's errors. In
// a file of its own, so that a program that keeps none links nothing of it.
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/secrets/system.hpp>

namespace vtr::net {

struct system_network::secret_lock::held {
  secrets::file_lock lock;
};
system_network::secret_lock::~secret_lock() { delete held_; }

std::optional<system_network::secret_lock> system_network::lock_secret(std::string_view path) {
  try {
    auto lock = secrets::lock(path);
    if (!lock)
      return std::nullopt;
    return secret_lock(new secret_lock::held{std::move(*lock)});
  } catch (const io_failure&) {
    // Where the file system knows no such locks, everybody gets one that holds nothing.
  }
  return secret_lock(nullptr);
}

std::optional<secret_file> system_network::read_secret(std::string_view path,
                                                       std::span<std::byte> out) {
  std::optional<secrets::found> found;
  bool good = false;
  try {
    found = secrets::read(path, out);
    good = true;
  } catch (const failure&) {
    // No file, not this user's to open, or a name too long: one error here.
  }
  if (!good)
    raise<io_failure>(secret_file_error::cannot_read);
  if (!found)
    return std::nullopt;
  // Of the file alone: who asks tells a person to change the file's rights.
  return secret_file{.size = found->size,
                     .others_can_read = found->others_can_read == secrets::known::yes,
                     .others_can_write = found->others_can_write == secrets::known::yes &&
                                         found->because != secrets::error::folder_is_open};
}

void system_network::write_secret(std::string_view path, std::span<const std::byte> bytes) {
  bool good = false;
  try {
    // On a stick too, whose files everybody can read: `read_secret` says that then.
    secrets::replace(path, bytes, secrets::if_possible);
    good = true;
  } catch (const failure& e) {
    // Some file systems have no call that waits for a name to be on the disk. The file is there.
    good = e.is(secrets::error::perhaps_lost);
  }
  if (!good)
    raise<io_failure>(secret_file_error::cannot_write);
}

} // namespace vtr::net
