// A file as the body of a request, sent from the disk piece by piece (vtr/web/body.hpp):
//
//   auto answer = co_await web.post(address, web::file("garden.jpg"),
//                                   {.extra = {{"Content-Type", "image/jpeg"}}});
//
// For programs with an operating system. The program's other tasks wait while the disk gives a
// piece of 16 KiB: with a disk that has to wake up first, or a file on another computer, that
// can be seconds.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream> // costs nothing beside <filesystem>, and only programs that send a file ask
#include <ios>
#include <optional>
#include <span>
#include <system_error>
#include <vtr/core/failure.hpp>

namespace vtr::web {

// Why a file cannot be sent.
enum class file_error : std::uint8_t {
  not_found,   // state_conflict
  cannot_read, // io_failure
};
constexpr error_list<file_error, 2> errors_of(file_error) noexcept {
  using enum file_error;
  return {"file",
          {{not_found, "there is no file with this name"},
           {cannot_read, "the file cannot be read: it may be a directory, or somebody else's, or "
                         "its disk fails"}}};
}
constexpr errc to_errc(file_error code) noexcept {
  return code == file_error::not_found ? errc::not_found : errc::io_failure;
}

// A file that is open until this goes, and that each request sends from its beginning. It is sent
// as long as it was when the request began: what others write behind its end meanwhile is left
// out, and one that got shorter throws web::error::body_too_short. So does one that never had as
// many bytes as the system says, as those under /sys, and on Windows one whose disk fails. A pipe
// has no size and is sent once.
class file {
public:
  // Throws: state_conflict (not_found), io_failure (cannot_read).
  explicit file(const std::filesystem::path& name) {
    std::error_code ignored;
    if (std::filesystem::is_directory(name, ignored) || // Linux opens one, and gives no byte
        from_.open(name, std::ios::in | std::ios::binary) == nullptr) {
      // One in a directory that nobody may look into is neither there nor not.
      if (std::filesystem::status(name, ignored).type() == std::filesystem::file_type::not_found)
        raise<state_conflict>(file_error::not_found);
      raise<io_failure>(file_error::cannot_read);
    }
  }

  // Throws: io_failure (cannot_read).
  std::size_t read(std::span<std::byte> room) {
    try {
      const auto got = from_.sgetn(reinterpret_cast<char*>(room.data()),
                                   static_cast<std::streamsize>(room.size()));
      return static_cast<std::size_t>(got);
    } catch (const std::ios::failure&) { // libstdc++ says so of a disk that fails
    }
    raise<io_failure>(file_error::cannot_read);
  }
  // From where it stands now; empty for a pipe, and for a file that says 0, as those under /proc
  // do whatever they hold.
  std::optional<std::uint64_t> size() {
    const std::streamoff here = from_.pubseekoff(0, std::ios::cur, std::ios::in);
    const std::streamoff end = from_.pubseekoff(0, std::ios::end, std::ios::in);
    if (here < 0 || end <= here)
      return std::nullopt;
    from_.pubseekoff(here, std::ios::beg, std::ios::in);
    return static_cast<std::uint64_t>(end - here);
  }
  bool rewind() {
    return from_.pubseekoff(0, std::ios::beg, std::ios::in) != std::streampos(std::streamoff(-1));
  }

private:
  std::filebuf from_;
};

} // namespace vtr::web
