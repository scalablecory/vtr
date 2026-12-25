// system_anchors over open(2) and read(2); contract in vtr/x509/system_anchors.hpp.
#include <vtr/x509/system_anchors.hpp>

#include <cerrno>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <utility>

namespace vtr::x509 {

namespace {

// Closes its descriptor.
class file {
public:
  explicit file(const char* path) noexcept : fd_(::open(path, O_RDONLY | O_CLOEXEC)) {}
  file(const file&) = delete;
  file& operator=(const file&) = delete;
  ~file() {
    if (fd_ >= 0)
      ::close(fd_);
  }
  [[nodiscard]] bool is_open() const noexcept { return fd_ >= 0; }

  // The whole text, or one byte more than read_pem takes.
  [[nodiscard]] std::string text() const {
    std::string all;
    constexpr std::size_t part = 64 * 1024;
    while (all.size() <= max_pem_text) {
      const std::size_t before = all.size();
      all.resize(before + part);
      const ::ssize_t got = ::read(fd_, all.data() + before, part);
      all.resize(before + (got > 0 ? static_cast<std::size_t>(got) : 0));
      if (got == 0)
        break;
      if (got < 0 && errno != EINTR)
        raise<io_failure>(anchors_error::unreadable);
    }
    return all;
  }

private:
  const int fd_;
};

} // namespace

certificate_list system_anchors(std::span<const char* const> files) {
  for (const char* path : files) {
    const file list(path);
    if (!list.is_open()) {
      if (errno == ENOENT || errno == ENOTDIR)
        continue;
      raise<io_failure>(anchors_error::unreadable);
    }
    auto read = read_pem_bundle(list.text());
    if (!read &&
        (read.error().why == pem_refusal::too_large || read.error().why == pem_refusal::too_many))
      raise<out_of_space>(anchors_error::too_large);
    if (!read || read->certificates().empty())
      raise<state_conflict>(anchors_error::no_list);
    return std::move(*read);
  }
  raise<state_conflict>(anchors_error::no_list);
}

} // namespace vtr::x509
