// The file that a system_network keeps a secret in: secrets' calls, with this network's errors. In
// a file of its own, so that a program that keeps none links nothing of it.
#include <cerrno>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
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

namespace {

// Why there is nothing to read at `path`, looked up after secrets could not.
secret_file_error why_not_read(std::string_view path) {
  struct ::stat about{};
  if (::stat(std::string(path).c_str(), &about) == 0)
    return S_ISREG(about.st_mode) ? secret_file_error::cannot_read : secret_file_error::no_file;
  switch (errno) {
  case EACCES: // for a folder on the way: the file's own rights are not asked here
    return secret_file_error::folder_shut;
  case ELOOP: // links that lead to each other
  case ENAMETOOLONG:
    return secret_file_error::no_file;
  default:
    return secret_file_error::cannot_read;
  }
}

// What helps where others can open the file; empty where `chmod 600` does.
std::string mend_of(secrets::error because) {
  if (because == secrets::error::somebody_elses)
    return "It belongs to another user of this computer, who can change it at any time: give this "
           "program a copy of its own, which that user cannot open.";
  if (because == secrets::error::given_to_others)
    return "That right looks meant, so another program may need it: leave the file as it is, and "
           "give this program a copy of its own, closed with chmod 600.";
  return {};
}

} // namespace

std::optional<secret_file> system_network::read_secret(std::string_view path,
                                                       std::span<std::byte> out) {
  std::optional<secrets::found> found;
  bool good = false;
  try {
    found = secrets::read(path, out);
    good = true;
  } catch (const failure&) {
    // why_not_read tells the reasons apart.
  }
  if (!good)
    raise<io_failure>(why_not_read(path));
  if (!found)
    return std::nullopt;
  // Of the file alone: who asks tells a person to change the file's rights.
  secret_file kept{.size = found->size,
                   .others_can_read = found->others_can_read == secrets::known::yes,
                   .others_can_write = found->others_can_write == secrets::known::yes &&
                                       found->because != secrets::error::folder_is_open};
  if (kept.others_can_read || kept.others_can_write)
    kept.mend = mend_of(found->because);
  return kept;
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
